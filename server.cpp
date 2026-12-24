// Splix.io server. See docs/DESIGN.md for the protocol and the threading rules.
#include <arpa/inet.h>
#include <cerrno>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include "game.h"

namespace
{
constexpr int kDefaultPort = 12345;
constexpr int kBacklog = 128;
constexpr size_t kMaxLine = 256;
constexpr int kMaxRoomId = 999999;
constexpr int kHelloTimeoutMs = 5000; // for the client's first datagram
constexpr int kIdleTimeoutMs = 1000;  // a client moves at least 5 times a second

bool verbose = false;
int stop_pipe[2] = {-1, -1};

void on_signal(int)
{
    const int saved = errno;
    [[maybe_unused]] ssize_t n = write(stop_pipe[1], "x", 1);
    errno = saved;
}

template <typename... Args>
void log(const Args &...args)
{
    if (verbose)
        (std::cout << ... << args) << std::endl;
}

enum class ClientState
{
    Naming,
    ChoosingRoom,
    InRoom,
    Playing
};

struct Client
{
    std::string name;
    std::string inbox; // bytes received but not yet ended by a newline
    ClientState state = ClientState::Naming;
    int room = -1;
};

// One player in one running game.
struct Session
{
    int udp = -1; // connected to the player; closed only by the session's own thread
    int tcp = -1;
    int room = -1;
    int id = 0;
    std::string name;
    bool joined = false; // on the board
    bool ended = false;
};

struct Room
{
    std::vector<int> members;                        // TCP sockets, in order of joining
    splix::Board board;
    std::map<int, std::shared_ptr<Session>> players; // by player id
};

class Server
{
public:
    explicit Server(int port) { listen_on(port); }
    ~Server() { close(listen_fd_); }
    void run();

private:
    // Everything below is guarded by mutex_. Methods named *_locked expect it to be held.
    std::mutex mutex_;
    std::condition_variable threads_done_;
    int threads_ = 0;
    std::map<int, Client> clients_; // by TCP socket
    std::map<int, Room> rooms_;
    std::mt19937 rng_{std::random_device{}()};

    int listen_fd_ = -1; // used only by the lobby thread

    void listen_on(int port);
    void accept_client();
    void read_client(int fd);
    bool handle_line_locked(int fd, const std::string &line);
    void drop_client_locked(int fd);
    void leave_room_locked(int fd);
    void send_rooms_locked(int fd);
    void send_members_locked(int fd);
    void start_game_locked(int fd);

    void play(std::shared_ptr<Session> session);
    bool join_board(Session &session);
    bool handle_datagram(Session &session, const std::string &message);
    void end_session_locked(Session &session);
    void broadcast_locked(const Room &room, const std::string &message, int except_id = 0);
};

// The lobby must never block on a slow client, so an unsent reply is dropped.
void send_tcp(int fd, const std::string &text)
{
    if (send(fd, text.data(), text.size(), MSG_NOSIGNAL | MSG_DONTWAIT) != static_cast<ssize_t>(text.size()))
        shutdown(fd, SHUT_RDWR); // the poll loop sees the hang-up and cleans up
}

void send_udp(int fd, const std::string &text)
{
    send(fd, text.data(), text.size(), MSG_NOSIGNAL | MSG_DONTWAIT);
}

void Server::listen_on(int port)
{
    listen_fd_ = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    int on = 1;
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(static_cast<uint16_t>(port));
    if (listen_fd_ < 0 || setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on) < 0 ||
        bind(listen_fd_, reinterpret_cast<sockaddr *>(&addr), sizeof addr) < 0 || listen(listen_fd_, kBacklog) < 0)
    {
        perror("cannot listen");
        exit(EXIT_FAILURE);
    }
    socklen_t len = sizeof addr;
    getsockname(listen_fd_, reinterpret_cast<sockaddr *>(&addr), &len);
    std::cout << "Server setup complete. Listening on port " << ntohs(addr.sin_port) << std::endl;
}

void Server::run()
{
    std::vector<pollfd> fds;
    while (true)
    {
        fds.assign({{stop_pipe[0], POLLIN, 0}, {listen_fd_, POLLIN, 0}});
        {
            std::lock_guard lock(mutex_);
            for (const auto &[fd, client] : clients_)
                fds.push_back({fd, POLLIN, 0});
        }
        if (poll(fds.data(), fds.size(), -1) < 0)
        {
            if (errno == EINTR)
                continue;
            perror("poll");
            break;
        }
        if (fds[0].revents)
            break;
        // Existing clients first: accept() may reuse the number of a socket closed here.
        for (size_t i = 2; i < fds.size(); ++i)
            if (fds[i].revents)
                read_client(fds[i].fd);
        if (fds[1].revents)
            accept_client();
    }

    std::unique_lock lock(mutex_);
    while (!clients_.empty())
        drop_client_locked(clients_.begin()->first);
    threads_done_.wait(lock, [this] { return threads_ == 0; });
}

void Server::accept_client()
{
    int fd = accept4(listen_fd_, nullptr, nullptr, SOCK_CLOEXEC);
    if (fd < 0)
    {
        const bool out_of_sockets = errno == EMFILE || errno == ENFILE;
        perror("accept");
        if (out_of_sockets)
            std::this_thread::sleep_for(std::chrono::milliseconds(50)); // do not spin until a socket frees up
        return;
    }
    std::lock_guard lock(mutex_);
    clients_[fd];
    log("client ", fd, " connected");
}

void Server::read_client(int fd)
{
    char buffer[1024];
    ssize_t n = recv(fd, buffer, sizeof buffer, MSG_DONTWAIT);
    if (n < 0 && (errno == EAGAIN || errno == EINTR))
        return;

    std::lock_guard lock(mutex_);
    if (n <= 0)
        return drop_client_locked(fd);

    std::string &inbox = clients_[fd].inbox;
    inbox.append(buffer, static_cast<size_t>(n));
    size_t end;
    while ((end = inbox.find('\n')) != std::string::npos)
    {
        std::string line = inbox.substr(0, end);
        inbox.erase(0, end + 1);
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.size() > kMaxLine || !handle_line_locked(fd, line))
            return drop_client_locked(fd);
    }
    if (inbox.size() > kMaxLine)
        drop_client_locked(fd);
}

// Returns false when the client broke the protocol and must be disconnected.
bool Server::handle_line_locked(int fd, const std::string &line)
{
    Client &client = clients_[fd];
    log("client ", fd, " sent: ", line);
    switch (client.state)
    {
    case ClientState::Naming:
        client.name = splix::clean_name(line);
        client.state = ClientState::ChoosingRoom;
        send_rooms_locked(fd);
        return true;

    case ClientState::ChoosingRoom:
    {
        if (line == "Return to Room Selection")
        {
            send_rooms_locked(fd);
            return true;
        }
        auto room = splix::parse_int(line);
        if (!room || *room < 0 || *room > kMaxRoomId)
            return false;
        client.room = *room;
        client.state = ClientState::InRoom;
        rooms_[*room].members.push_back(fd);
        send_members_locked(fd);
        return true;
    }

    case ClientState::InRoom:
        if (line == "start")
        {
            start_game_locked(fd);
            return true;
        }
        if (line != "Return to Room Selection")
            return false;
        leave_room_locked(fd);
        client.state = ClientState::ChoosingRoom;
        send_rooms_locked(fd);
        return true;

    case ClientState::Playing:
        return false; // moves arrive over UDP; nothing is expected here
    }
    return false;
}

void Server::leave_room_locked(int fd)
{
    Client &client = clients_[fd];
    auto it = rooms_.find(client.room);
    if (it == rooms_.end())
        return;
    Room &room = it->second;
    // Copy first: ending a session removes it from the map.
    std::vector<std::shared_ptr<Session>> own;
    for (const auto &[id, session] : room.players)
        if (session->tcp == fd)
            own.push_back(session);
    for (const auto &session : own)
        end_session_locked(*session);
    std::erase(room.members, fd);
    client.room = -1;
    if (room.members.empty())
        rooms_.erase(it);
}

void Server::drop_client_locked(int fd)
{
    leave_room_locked(fd);
    clients_.erase(fd);
    close(fd);
    log("client ", fd, " disconnected");
}

void Server::send_rooms_locked(int fd)
{
    std::string text = std::to_string(rooms_.size()) + "\n";
    for (const auto &[id, room] : rooms_)
        text += std::to_string(id) + " " + std::to_string(room.members.size()) + "\n";
    send_tcp(fd, text);
}

void Server::send_members_locked(int fd)
{
    const Room &room = rooms_[clients_[fd].room];
    std::string text = std::to_string(room.members.size()) + "\n";
    for (int member : room.members)
        text += clients_[member].name + "\n";
    send_tcp(fd, text);
}

void Server::start_game_locked(int fd)
{
    Client &client = clients_[fd];
    Room &room = rooms_[client.room];

    auto session = std::make_shared<Session>();
    session->tcp = fd;
    session->room = client.room;
    session->name = client.name;
    for (int id = 1; id <= splix::kMaxPlayers && !session->id; ++id)
        if (!room.players.count(id))
            session->id = id;

    // Bind before replying, so the client's first datagram always finds the socket.
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    socklen_t len = sizeof addr;
    if (session->id)
        session->udp = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    bool ready = session->udp >= 0 && bind(session->udp, reinterpret_cast<sockaddr *>(&addr), len) == 0 &&
                 getsockname(session->udp, reinterpret_cast<sockaddr *>(&addr), &len) == 0;
    if (ready)
    {
        try
        {
            std::thread(&Server::play, this, session).detach();
        }
        catch (const std::system_error &)
        {
            ready = false;
        }
    }
    if (!ready)
    {
        if (session->udp >= 0)
            close(session->udp);
        send_tcp(fd, "0\n"); // no port: the game is full or the server is out of resources
        send_members_locked(fd);
        return;
    }
    ++threads_;
    room.players[session->id] = session;
    client.state = ClientState::Playing;
    send_tcp(fd, std::to_string(ntohs(addr.sin_port)) + "\n");
}

// Body of a session's thread.
void Server::play(std::shared_ptr<Session> session)
{
    pollfd pfd{session->udp, POLLIN, 0};
    char buffer[256];
    sockaddr_in peer{};
    socklen_t len = sizeof peer;

    // Connecting the socket makes the kernel discard datagrams from anyone else.
    bool playing = poll(&pfd, 1, kHelloTimeoutMs) > 0 &&
                   recvfrom(session->udp, buffer, sizeof buffer, 0, reinterpret_cast<sockaddr *>(&peer), &len) >= 0 &&
                   connect(session->udp, reinterpret_cast<sockaddr *>(&peer), len) == 0 && join_board(*session);
    while (playing)
    {
        if (poll(&pfd, 1, kIdleTimeoutMs) <= 0)
            break;
        ssize_t n = recv(session->udp, buffer, sizeof buffer, MSG_DONTWAIT);
        if (n < 0 && errno != EAGAIN && errno != EINTR)
            break; // the client closed its socket
        // Once another thread has shut the socket down, poll() always reports it readable but recv()
        // says EAGAIN, so handle_datagram() must run even without data to notice that the session ended.
        playing = handle_datagram(*session, std::string(buffer, n > 0 ? static_cast<size_t>(n) : 0));
    }

    std::lock_guard lock(mutex_);
    end_session_locked(*session);
    close(session->udp);
    if (--threads_ == 0)
        threads_done_.notify_all();
}

bool Server::join_board(Session &session)
{
    // The three datagrams must reach the client before any move by another player,
    // so the lock is held until all of them are sent.
    std::lock_guard lock(mutex_);
    if (session.ended)
        return false;
    Room &room = rooms_[session.room];
    auto spawn = room.board.find_spawn(rng_);
    if (!spawn)
        return false;
    session.joined = true;

    std::string names;
    for (const auto &[id, player] : room.players)
        if (player->joined)
            names += player->name + " " + std::to_string(id) + " ";
    send_udp(session.udp, names);
    broadcast_locked(room, session.name + " " + std::to_string(session.id) + " " + std::to_string(spawn->first) + " " +
                               std::to_string(spawn->second));
    send_udp(session.udp, room.board.serialize());
    room.board.claim_start(session.id, spawn->first, spawn->second);
    log("player ", session.name, " joined room ", session.room, " as ", session.id);
    return true;
}

// Returns false when the session is over.
bool Server::handle_datagram(Session &session, const std::string &message)
{
    auto position = splix::parse_position(message);
    std::lock_guard lock(mutex_);
    if (session.ended)
        return false;
    if (!position || position->id != session.id)
        return true; // ignore garbage

    Room &room = rooms_[session.room];
    broadcast_locked(room, session.name + " " + message, session.id);
    auto outcome = room.board.move(session.id, position->y, position->x);
    if (outcome.result == splix::MoveResult::Killed)
    {
        auto victim = room.players.find(outcome.victim);
        if (victim != room.players.end())
            end_session_locked(*std::shared_ptr<Session>(victim->second));
    }
    return outcome.result != splix::MoveResult::Died;
}

void Server::end_session_locked(Session &session)
{
    if (session.ended)
        return;
    session.ended = true;
    shutdown(session.udp, SHUT_RD); // wakes the session's thread, which closes the socket

    Room &room = rooms_[session.room];
    room.players.erase(session.id);
    room.board.remove(session.id);
    if (session.joined)
        broadcast_locked(room, "leave " + std::to_string(session.id) + " -1 -1");

    // Back in the room, the client waits for the list of members.
    clients_[session.tcp].state = ClientState::InRoom;
    send_members_locked(session.tcp);
    log("player ", session.id, " left the game in room ", session.room);
}

void Server::broadcast_locked(const Room &room, const std::string &message, int except_id)
{
    for (const auto &[id, player] : room.players)
        if (player->joined && id != except_id)
            send_udp(player->udp, message);
}
} // namespace

int main(int argc, char **argv)
{
    int port = kDefaultPort;
    for (int i = 1; i < argc; ++i)
    {
        auto value = splix::parse_int(argv[i]);
        if (std::string(argv[i]) == "-v")
            verbose = true;
        else if (value && *value >= 0 && *value <= 65535)
            port = *value;
        else
        {
            std::cerr << "usage: " << argv[0] << " [-v] [port]\n";
            return EXIT_FAILURE;
        }
    }
    if (pipe(stop_pipe) < 0)
    {
        perror("pipe");
        return EXIT_FAILURE;
    }
    struct sigaction action{};
    action.sa_handler = on_signal;
    sigaction(SIGINT, &action, nullptr);
    sigaction(SIGTERM, &action, nullptr);

    Server server(port);
    server.run();
    return 0;
}
