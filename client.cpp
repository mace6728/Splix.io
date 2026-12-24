#include "header.h"
#include "replica.h"

#include <atomic>
#include <mutex>
#include <thread>

// colors
#define COLOR_CORAL 15
#define COLOR_PURPLE 16
#define COLOR_TEAL 17
#define COLOR_DEEPGRAY 18
#define COLOR_GRAY 19

std::string server_ip = SERVER_IP;
int map[MAP_HEIGHT][MAP_WIDTH];
Player player;
TcpContent tcp;
UdpContent udp;
std::vector<std::pair<int, int>> room_info;
std::vector<std::string> member_info;

// Datagrams received during a game, filled by the listener thread.
struct Inbox
{
    std::mutex mutex;
    std::queue<std::string> messages;
    std::atomic<bool> closed{false}; // the server ended this player's session

    bool pop(std::string &message)
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (messages.empty())
            return false;
        message = std::move(messages.front());
        messages.pop();
        return true;
    }
};

// Receives datagrams until the socket is shut down. Joins its thread on every exit path.
class Listener
{
public:
    explicit Listener(int fd) : fd_(fd), thread_([this] { listen(); }) {}
    ~Listener()
    {
        shutdown(fd_, SHUT_RDWR);
        thread_.join();
        close(fd_);
    }
    Inbox inbox;

private:
    int fd_;
    std::thread thread_;

    void listen()
    {
        char buffer[BUFFER_SIZE];
        while (true)
        {
            ssize_t n = recv(fd_, buffer, sizeof(buffer), 0);
            if (n < 0 && errno == EINTR)
                continue;
            if (n <= 0)
                break;
            std::lock_guard<std::mutex> lock(inbox.mutex);
            inbox.messages.emplace(buffer, n);
        }
        inbox.closed = true;
    }
};

// Copies the replica into what the windows draw.
void refresh_view(const splix::Replica &game, std::vector<Player> &players)
{
    game.render(map);
    auto scores = game.scores();
    for (int i = 0; i < (int)players.size(); i++)
    {
        auto it = game.players().find(i + 1);
        players[i].score = it == game.players().end() ? 0 : scores[i + 1];
        snprintf(players[i].name, name_length, "%s", it == game.players().end() ? "" : it->second.name.c_str());
    }
    player.score = scores[player.id];
}

// Returns true if the player died, false if they quit.
bool game_loop(Splix_Window *splix_win, Status_Window *stat_win, Ranking_Window *rank_win)
{
    nodelay(splix_win->win, TRUE);
    keypad(splix_win->win, TRUE);
    setlocale(LC_ALL, "");
    curs_set(0);

    splix::Replica game;
    udp.udp_connect();
    std::string names, self, board;
    if (!udp.receive(names) || !udp.receive(self) || !udp.receive(board))
    {
        close(udp.sockfd);
        return true;
    }
    game.load_names(names);
    if (!game.load_self(self) || !game.load_board(board))
    {
        close(udp.sockfd);
        return true;
    }
    Listener listener(udp.sockfd);

    std::vector<Player> players(splix::kMaxPlayers);
    for (int i = 0; i < (int)players.size(); i++)
        players[i].init({0, 0}, {0, 0}, i + 1, Mode::NORMAL, 0, 0, 0);
    const splix::RemotePlayer &me = game.players().at(game.self());
    player.init({me.y, me.x}, {0, 1}, game.self(), Mode::NORMAL, acc_time, 0, 0);

    splix_win->draw();
    refresh_view(game, players);
    splix_win->render_game(player);

    stat_win->draw();
    stat_win->display_player_status("NORMAL", player);
    stat_win->update_timer(player.acceleration_timer, player.cooldown_timer);
    wrefresh(stat_win->win);

    rank_win->draw();
    rank_win->update_ranking(players);
    GameTicker ticker_slow(5);
    GameTicker ticker_normal(10);
    GameTicker ticker_fast(30);
    while (true)
    {
        curs_set(0);
        bool changed = false;
        std::string message;
        while (listener.inbox.pop(message))
        {
            changed = true;
            if (!game.apply(message))
            {
                splix_win->exit_game(0);
                return true;
            }
        }
        if (listener.inbox.closed)
        {
            splix_win->exit_game(0);
            return true;
        }

        if ((player.mode == Mode::NORMAL && ticker_normal.is_tick_due()) ||
            (player.mode == Mode::FAST && ticker_fast.is_tick_due()) || (player.mode == Mode::SLOW && ticker_slow.is_tick_due()))
        {
            int ch = wgetch(splix_win->win);
            std::pair<int, int> new_direction = player.direction;
            flushinp();
            if (ch != ERR)
            {
                switch (ch)
                {
                case 'q':
                    player.coordinate_x = -1;
                    player.coordinate_y = -1;
                    udp.send_server_position(player);
                    splix_win->exit_game(1);
                    return false;
                case 'w':
                case KEY_UP:
                    new_direction = {-1, 0};
                    break;
                case 's':
                case KEY_DOWN:
                    new_direction = {1, 0};
                    break;
                case 'a':
                case KEY_LEFT:
                    new_direction = {0, -1};
                    break;
                case 'd':
                case KEY_RIGHT:
                    new_direction = {0, 1};
                    break;
                case 'f':
                    if (player.mode == Mode::FAST)
                    {
                        player.mode = Mode::NORMAL;
                    }
                    else if (player.cooldown_timer == 0)
                    {
                        player.mode = Mode::FAST;
                        if (player.acceleration_timer == 0)
                            player.acceleration_timer = acc_time;
                    }
                    break;
                case 'g':
                    if (player.mode == Mode::SLOW && player.cooldown_timer == 0)
                    {
                        player.mode = Mode::NORMAL;
                    }
                    else
                    {
                        player.mode = Mode::SLOW;
                    }
                    break;
                default:
                    break;
                }
                if (new_direction.first != -player.direction.first &&
                    new_direction.second != -player.direction.second)
                {
                    player.direction = new_direction;
                }
            }

            // Handle timers
            if (player.mode == Mode::FAST && player.acceleration_timer > 0)
            {
                player.acceleration_timer--;
                if (player.acceleration_timer == 0)
                {
                    player.mode = Mode::SLOW;
                    player.cooldown_timer = cool_time;
                }
            }
            if ((player.mode == Mode::NORMAL || player.mode == Mode::SLOW) && player.acceleration_timer > 0 && player.acceleration_timer < acc_time)
            {
                player.acceleration_timer++;
            }
            else if (player.cooldown_timer > 0)
            {
                player.cooldown_timer--;
                if (player.cooldown_timer == 0)
                {
                    player.acceleration_timer = acc_time;
                    player.mode = Mode::NORMAL;
                }
            }
            // Update position
            player.coordinate_y += player.direction.first;
            player.coordinate_x += player.direction.second;
            stat_win->display_player_status((player.mode == Mode::FAST) ? "BURST" : (player.mode == Mode::NORMAL) ? "NORMAL"
                                                                                                                  : "SLOW",
                                            player);
            stat_win->update_timer(player.acceleration_timer, player.cooldown_timer);
            wrefresh(stat_win->win);
            udp.send_server_position(player);
            if (!game.move_self(player.coordinate_y, player.coordinate_x))
            {
                splix_win->exit_game(0);
                return true;
            }
            changed = true;
        }
        if (changed)
        {
            refresh_view(game, players);
            rank_win->update_ranking(players);
            splix_win->render_game(player);
        }
        else
        {
            napms(2); // do not spin between ticks
        }
    }
}

int main(int argc, char **argv)
{
    if (argc > 3)
    {
        fprintf(stderr, "usage: %s [server_ip] [port]\n", argv[0]);
        return 1;
    }
    if (argc > 1)
        server_ip = argv[1];
    if (argc > 2)
        tcp.port = atoi(argv[2]);
    in_addr parsed;
    if (inet_pton(AF_INET, server_ip.c_str(), &parsed) != 1)
    {
        fprintf(stderr, "not an IPv4 address: %s\n", server_ip.c_str());
        return 1;
    }
    signal(SIGPIPE, SIG_IGN);
    setlocale(LC_ALL, "");
    initscr();
    start_color();
    use_default_colors();
    cbreak();
    keypad(stdscr, TRUE);
    init_color(COLOR_GRAY, 500, 500, 500);
    init_color(COLOR_PURPLE, 800, 400, 900);   // Light Purple
    init_color(COLOR_TEAL, 200, 700, 700);     // Light Teal
    init_color(COLOR_CORAL, 1000, 500, 400);   // Coral
    init_color(COLOR_DEEPGRAY, 300, 300, 300); // Dark Gray
    init_color(COLOR_WHITE, 1000, 1000, 1000); // White

    init_pair(0, COLOR_BLACK, -1);
    init_pair(1, COLOR_RED, -1);
    init_pair(2, COLOR_GREEN, -1);
    init_pair(3, COLOR_YELLOW, -1);
    init_pair(4, COLOR_BLUE, -1);
    init_pair(5, COLOR_MAGENTA, -1);
    init_pair(6, COLOR_CYAN, -1);
    init_pair(7, COLOR_WHITE, -1);
    // custom colors
    init_pair(8, COLOR_CORAL, -1);
    init_pair(9, COLOR_PURPLE, -1);
    init_pair(10, COLOR_TEAL, -1);

    // preserved color

    init_pair(18, COLOR_RED, COLOR_WHITE);
    init_pair(19, COLOR_GRAY, -1);
    init_pair(20, COLOR_BLACK, COLOR_WHITE);

    GameStatus status = GameStatus::INITIAL;

    // windows
    Initial_Window init_win(HEIGHT_INIT_WIN, WIDTH_INIT_WIN, (LINES - HEIGHT_INIT_WIN) / 2, (COLS - WIDTH_INIT_WIN) / 2);
    Rule_Window rule_win(13, 37, (LINES - 7) / 2, (COLS - 37) / 2);
    Input_Window input_win(HEIGHT_INIT_WIN / 13, WIDTH_INIT_WIN / 3, (HEIGHT_INIT_WIN - HEIGHT_INIT_WIN / 13) / 2.5, (COLS - WIDTH_INIT_WIN / 3) / 2);

    Select_Room_Window select_room_win(HEIGHT_INIT_WIN, WIDTH_INIT_WIN, (LINES - HEIGHT_INIT_WIN) / 2, (COLS - WIDTH_INIT_WIN) / 2);

    Create_Room_Window create_win(HEIGHT_INIT_WIN, WIDTH_INIT_WIN, (LINES - HEIGHT_INIT_WIN) / 2, (COLS - WIDTH_INIT_WIN) / 2);
    CR_Input_Window cr_input_win(HEIGHT_INIT_WIN / 13, WIDTH_INIT_WIN / 3, (HEIGHT_INIT_WIN - HEIGHT_INIT_WIN / 12) / 2.5, (COLS - WIDTH_INIT_WIN / 3) / 2);

    Room_Window room_win(HEIGHT_INIT_WIN, WIDTH_INIT_WIN, (LINES - HEIGHT_INIT_WIN) / 2, (COLS - WIDTH_INIT_WIN) / 2);

    Status_Window stat_win(HEIGHT_GAME_WIN / 5, WIDTH_GAME_WIN / 4, (LINES - HEIGHT_GAME_WIN) / 2, (COLS + WIDTH_GAME_WIN) / 2);
    Splix_Window splix_win(HEIGHT_GAME_WIN, WIDTH_GAME_WIN, (LINES - HEIGHT_GAME_WIN) / 2, (COLS - WIDTH_GAME_WIN) / 2);
    Ranking_Window rank_win(stat_win.height * 2, stat_win.width, stat_win.starty + stat_win.height, stat_win.startx);

    Gameover_Window gameover_win(HEIGHT_GAME_WIN, WIDTH_GAME_WIN, (LINES - HEIGHT_GAME_WIN) / 2, (COLS - WIDTH_GAME_WIN) / 2);

    while (true)
    {
        switch (status)
        {
        case GameStatus::INITIAL:
            member_info.clear();
            room_info.clear();
            init_win.draw();
            init_win.Rendertitle();
            init_win.Show_Instruction();
            wrefresh(init_win.win);
            rule_win.draw();
            rule_win.Show_Rules();
            input_win.draw();
            input_win.get_user_input(); // can't not get empty name
            strcpy(player.name, input_win.name);
            tcp.tcp_connect();
            tcp.send_server_name(player.name);
            status = GameStatus::ROOM_SELECTION;
            break;

        case GameStatus::ROOM_SELECTION:
            room_info.clear();
            tcp.receive_room_info(room_info);
            select_room_win.clean();
            select_room_win.draw();
            select_room_win.Render_select_room();
            select_room_win.select_room(room_info);

            if (select_room_win.selected_room == room_info.size() + 1)
            {
                status = GameStatus::INITIAL;
                close(tcp.sockfd);
                break;
            }

            else if (select_room_win.selected_room == room_info.size())
            {
                if (room_info.size() >= ROOM_LIMIT)
                {
                    Window full_win(5, 30, (LINES - 5) / 2, (COLS - 30) / 2);
                    full_win.draw();
                    mvwprintw(full_win.win, 2, (full_win.width - 17) / 2, "Room is full now");
                    wgetch(full_win.win);
                    full_win.clean();
                    status = GameStatus::ROOM_SELECTION;
                    break;
                }
                else
                {
                    create_win.clean();
                    create_win.draw();
                    create_win.Render_create_room();
                    cr_input_win.draw();
                    create_win.Show_Instruction();
                    wrefresh(create_win.win);
                    cr_input_win.get_user_input();
                    create_win.Show_choice();
                    if (create_win.selected_choice == 1)
                    {
                        player.room_id = atoi(cr_input_win.id);
                    }
                    else
                    {
                        status = GameStatus::ROOM_SELECTION;
                        tcp.send_return_to_room_selection();
                        break;
                    }
                }
                tcp.send_server_room_id(player.room_id); // send id to server, if room exist, join
            }

            else
            {
                player.room_id = room_info[select_room_win.selected_room].first;
                tcp.send_server_room_id(room_info[select_room_win.selected_room].first);
            }

            status = GameStatus::INSIDE_ROOM;
            break;

        case GameStatus::INSIDE_ROOM:
            room_win.draw();
            room_win.Render_room();
            member_info.clear();
            tcp.receive_member_info(member_info);
            room_win.inside_room(member_info, player.room_id);
            if (room_win.selected_object == member_info.size())
            {
                status = GameStatus::GAMING;
            }
            else if (room_win.selected_object == member_info.size() + 1)
            {
                status = GameStatus::ROOM_SELECTION;
                tcp.send_return_to_room_selection();
            }
            break;

        case GameStatus::GAMING:
            noecho();
            tcp.send_start();
            tcp.receive_port(udp.port);
            if (udp.port == 0)
            {
                Window full_win(5, 30, (LINES - 5) / 2, (COLS - 30) / 2);
                full_win.draw();
                mvwprintw(full_win.win, 2, (full_win.width - 20) / 2, "This game is full now");
                wgetch(full_win.win);
                full_win.clean();
                status = GameStatus::INSIDE_ROOM;
                break;
            }
            if (game_loop(&splix_win, &stat_win, &rank_win))
            {
                status = GameStatus::GAME_OVER;
            }
            else
            {
                status = GameStatus::INSIDE_ROOM;
            };
            splix_win.clean();
            stat_win.clean();
            rank_win.clean();
            echo();
            break;
        case GameStatus::GAME_OVER:
            // show game over
            curs_set(0);
            gameover_win.render_gameover();
            sleep(1);
            gameover_win.clean();
            status = GameStatus::INSIDE_ROOM;
            break;
        }
        // after game over
    }
    return 0;
}