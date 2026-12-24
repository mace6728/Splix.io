// Load generator: fills rooms with bots and measures how long the server takes to
// pass each move on to the other players in the room. Prints one line of JSON.
//
// Every bot circles inside its own starting territory. It never dies, and each step
// makes the server look for captured cells, which is its most expensive kind of move.
#include <algorithm>
#include <arpa/inet.h>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <netinet/in.h>
#include <queue>
#include <string>
#include <sys/epoll.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>

using Clock = std::chrono::steady_clock;

// One lap round the edge of the 5x5 starting territory. A delay longer than a lap could not be
// told apart from a short one, so the lap must take longer than the server's idle timeout.
static constexpr std::array<std::pair<int, int>, 16> kRing = {{{-2, -2}, {-2, -1}, {-2, 0}, {-2, 1}, {-2, 2}, {-1, 2},
                                                               {0, 2}, {1, 2}, {2, 2}, {2, 1}, {2, 0}, {2, -1},
                                                               {2, -2}, {1, -2}, {0, -2}, {-1, -2}}};

struct Bot
{
    int tcp = -1, udp = -1;
    int room = 0;
    int id = 0, y = 0, x = 0;
    int greeting = 0; // of the three datagrams that start a game, how many arrived
    int step = 0;
    std::array<Clock::time_point, kRing.size()> sent{}; // when it last moved to each cell
};

[[noreturn]] static void fail(const std::string &what)
{
    std::fprintf(stderr, "loadgen: %s (%s)\n", what.c_str(), strerror(errno));
    std::exit(1);
}

static std::string read_line(int fd)
{
    std::string line;
    char c;
    while (true)
    {
        if (recv(fd, &c, 1, 0) != 1)
            fail("server closed the connection");
        if (c == '\n')
            return line;
        line += c;
    }
}

static void read_list(int fd)
{
    for (int n = std::stoi(read_line(fd)); n > 0; --n)
        read_line(fd);
}

static void send_line(int fd, const std::string &line)
{
    std::string text = line + "\n";
    if (send(fd, text.data(), text.size(), MSG_NOSIGNAL) != static_cast<ssize_t>(text.size()))
        fail("send");
}

// CPU seconds used so far by a process, all threads included.
static double cpu_seconds(int pid)
{
    std::ifstream in("/proc/" + std::to_string(pid) + "/stat");
    std::string text((std::istreambuf_iterator<char>(in)), {});
    unsigned long user = 0, system = 0;
    size_t end = text.rfind(')');
    if (end == std::string::npos ||
        std::sscanf(text.c_str() + end + 1, " %*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %lu %lu", &user, &system) != 2)
        fail("cannot read the server's CPU time");
    return static_cast<double>(user + system) / static_cast<double>(sysconf(_SC_CLK_TCK));
}

static double percentile(std::vector<double> &sorted, double p)
{
    return sorted.empty() ? 0 : sorted[static_cast<size_t>(p * static_cast<double>(sorted.size() - 1))];
}

class LoadGenerator
{
public:
    LoadGenerator(sockaddr_in server, int rooms, int players, double hz, double seconds, int pid)
        : server_(server), rooms_(rooms), players_(players), pid_(pid), seconds_(seconds),
          period_(std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(1 / hz)))
    {
        bots_.resize(static_cast<size_t>(rooms * players));
        by_id_.assign(static_cast<size_t>(rooms), std::vector<Bot *>(static_cast<size_t>(players) + 1));
        epoll_ = epoll_create1(0);
    }

    void run()
    {
        for (size_t i = 0; i < bots_.size(); ++i)
            enter_room(bots_[i], static_cast<int>(i) % rooms_);
        for (Bot &bot : bots_)
        {
            start_game(bot);
            work(Clock::now()); // those already playing must keep moving
        }
        auto deadline = Clock::now() + std::chrono::seconds(5);
        while (playing_ < bots_.size())
        {
            if (Clock::now() > deadline)
                fail("only " + std::to_string(playing_) + " bots got into a game");
            work(Clock::now() + std::chrono::milliseconds(10));
        }
        work(Clock::now() + std::chrono::seconds(1)); // warm up

        measuring_ = true;
        const auto begin = Clock::now();
        const double cpu = cpu_seconds(pid_), own_cpu = cpu_seconds(getpid());
        work(begin + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(seconds_)));
        const double elapsed = std::chrono::duration<double>(Clock::now() - begin).count();
        const double cpu_used = cpu_seconds(pid_) - cpu, own_used = cpu_seconds(getpid()) - own_cpu;
        measuring_ = false;
        window_end_ = Clock::now();
        work(Clock::now() + std::chrono::milliseconds(300)); // moves still in flight

        std::sort(latencies_.begin(), latencies_.end());
        std::sort(lags_.begin(), lags_.end());
        std::printf("{\"rooms\": %d, \"players\": %zu, \"moves_per_s\": %.0f, \"expected\": %zu, \"delivered\": %zu, "
                    "\"p50_us\": %.0f, \"p99_us\": %.0f, \"max_us\": %.0f, \"server_cpu\": %.3f, "
                    "\"generator_cpu\": %.3f, \"generator_lag_p99_us\": %.0f}\n",
                    rooms_, bots_.size(), static_cast<double>(lags_.size()) / elapsed, expected_, latencies_.size(),
                    percentile(latencies_, 0.5), percentile(latencies_, 0.99), percentile(latencies_, 1),
                    cpu_used / elapsed, own_used / elapsed, percentile(lags_, 0.99));
    }

private:
    struct Turn
    {
        Clock::time_point due;
        Bot *bot;
        bool operator<(const Turn &other) const { return due > other.due; }
    };

    sockaddr_in server_;
    int rooms_, players_, pid_, epoll_ = -1;
    double seconds_;
    Clock::duration period_;
    std::vector<Bot> bots_;
    std::vector<std::vector<Bot *>> by_id_; // [room][player id]
    std::priority_queue<Turn> turns_;
    size_t playing_ = 0, expected_ = 0;
    bool measuring_ = false;
    Clock::time_point window_begin_{}, window_end_ = Clock::time_point::max();
    std::vector<double> latencies_, lags_; // microseconds

    void enter_room(Bot &bot, int room)
    {
        bot.room = room;
        bot.tcp = socket(AF_INET, SOCK_STREAM, 0);
        if (bot.tcp < 0 || connect(bot.tcp, reinterpret_cast<sockaddr *>(&server_), sizeof server_) < 0)
            fail("connect");
        send_line(bot.tcp, "bot");
        read_list(bot.tcp);
        send_line(bot.tcp, std::to_string(room));
        read_list(bot.tcp);
    }

    void start_game(Bot &bot)
    {
        send_line(bot.tcp, "start");
        sockaddr_in address = server_;
        address.sin_port = htons(static_cast<uint16_t>(std::stoi(read_line(bot.tcp))));
        bot.udp = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK, 0);
        if (!address.sin_port || bot.udp < 0 || connect(bot.udp, reinterpret_cast<sockaddr *>(&address), sizeof address) < 0)
            fail("cannot start a game");
        epoll_event event{};
        event.events = EPOLLIN;
        event.data.ptr = &bot;
        epoll_ctl(epoll_, EPOLL_CTL_ADD, bot.udp, &event);
        send(bot.udp, "ack", 3, 0);
    }

    // Sends moves when they are due and handles what arrives, until the given time.
    void work(Clock::time_point until)
    {
        do
        {
            auto now = Clock::now();
            while (!turns_.empty() && turns_.top().due <= now)
            {
                Turn turn = turns_.top();
                turns_.pop();
                move(*turn.bot, turn.due);
                turns_.push({turn.due + period_, turn.bot});
                now = Clock::now();
            }
            auto next = turns_.empty() ? until : std::min(until, turns_.top().due);
            // Rounds down, so the last millisecond before a move is spent polling.
            auto wait = std::chrono::duration_cast<std::chrono::milliseconds>(next - now).count();
            epoll_event events[256];
            int n = epoll_wait(epoll_, events, 256, static_cast<int>(std::max<long>(wait, 0)));
            for (int i = 0; i < n; ++i)
                receive(*static_cast<Bot *>(events[i].data.ptr));
        } while (Clock::now() < until);
    }

    void move(Bot &bot, Clock::time_point due)
    {
        const size_t cell = static_cast<size_t>(bot.step++) % kRing.size();
        char text[64];
        int length = std::snprintf(text, sizeof text, "%d %d %d", bot.id, bot.y + kRing[cell].first, bot.x + kRing[cell].second);
        bot.sent[cell] = Clock::now();
        if (measuring_)
        {
            lags_.push_back(std::chrono::duration<double, std::micro>(bot.sent[cell] - due).count());
            expected_ += static_cast<size_t>(players_ - 1);
            if (window_begin_ == Clock::time_point{})
                window_begin_ = bot.sent[cell];
        }
        send(bot.udp, text, static_cast<size_t>(length), 0);
    }

    void receive(Bot &bot)
    {
        static char buffer[65536];
        ssize_t n;
        while ((n = recv(bot.udp, buffer, sizeof buffer - 1, 0)) >= 0)
        {
            const auto now = Clock::now();
            buffer[n] = '\0';
            if (bot.greeting < 3)
            {
                if (++bot.greeting == 2 && std::sscanf(buffer, "%*s %d %d %d", &bot.id, &bot.y, &bot.x) != 3)
                    fail("unexpected greeting");
                if (bot.greeting == 3)
                {
                    by_id_[static_cast<size_t>(bot.room)].at(static_cast<size_t>(bot.id)) = &bot;
                    turns_.push({now, &bot});
                    ++playing_;
                }
                continue;
            }
            int id, y, x;
            if (std::sscanf(buffer, "%*s %d %d %d", &id, &y, &x) != 3)
                fail("unexpected datagram");
            if (!std::strncmp(buffer, "leave ", 6))
                fail("a bot was removed from its game");
            const Bot *sender = by_id_[static_cast<size_t>(bot.room)].at(static_cast<size_t>(id));
            if (!sender || window_begin_ == Clock::time_point{})
                continue;
            for (size_t cell = 0; cell < kRing.size(); ++cell)
                if (y == sender->y + kRing[cell].first && x == sender->x + kRing[cell].second &&
                    sender->sent[cell] >= window_begin_ && sender->sent[cell] < window_end_)
                    latencies_.push_back(std::chrono::duration<double, std::micro>(now - sender->sent[cell]).count());
        }
        if (errno != EAGAIN)
            fail("a bot lost its game");
    }
};

int main(int argc, char **argv)
{
    sockaddr_in server{};
    server.sin_family = AF_INET;
    if (argc != 8 || inet_pton(AF_INET, argv[1], &server.sin_addr) != 1)
    {
        std::fprintf(stderr, "usage: %s <ip> <port> <rooms> <players per room> <moves per second> <seconds> <server pid>\n", argv[0]);
        return 1;
    }
    server.sin_port = htons(static_cast<uint16_t>(std::atoi(argv[2])));
    rlimit limit{};
    getrlimit(RLIMIT_NOFILE, &limit);
    limit.rlim_cur = limit.rlim_max;
    setrlimit(RLIMIT_NOFILE, &limit);
    LoadGenerator(server, std::atoi(argv[3]), std::atoi(argv[4]), std::atof(argv[5]), std::atof(argv[6]), std::atoi(argv[7])).run();
    return 0;
}
