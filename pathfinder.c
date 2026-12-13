#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif

#include <assert.h>
#include <limits.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#include <conio.h>
#include <io.h>
#include <windows.h>
#ifndef ENABLE_VIRTUAL_TERMINAL_PROCESSING
#define ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004
#endif
#else
#include <sys/select.h>
#include <termios.h>
#include <unistd.h>
#endif

#define ROWS      13
#define COLS      19
#define COST_OPEN 1
#define COST_MUD  5
#define LOG_LINES 4

/* ANSI escape helpers */
#define ANSI_RESET   "\033[0m"
#define ANSI_BOLD    "\033[1m"
#define ANSI_CLEAR   "\033[2J\033[H"
#define ANSI_HOME    "\033[H"
#define ANSI_EOL     "\033[K"
#define ANSI_HIDE_C  "\033[?25l"
#define ANSI_SHOW_C  "\033[?25h"

#define FG_RED       "\033[31m"
#define FG_GREEN     "\033[32m"
#define FG_YELLOW    "\033[33m"
#define FG_BLUE      "\033[34m"
#define FG_CYAN      "\033[36m"
#define FG_GRAY      "\033[90m"

#define BG_GREEN     "\033[42;30m"
#define BG_RED       "\033[41;97m"
#define BG_YELLOW    "\033[43;30m"
#define BG_CYAN      "\033[46;30m"
#define BG_BLUE      "\033[44;97m"
#define BG_MAGENTA   "\033[45;97m"
#define BG_GRAY      "\033[100;97m"
#define BG_BROWN     "\033[48;5;94;97m"

typedef enum {
    STATE_UNVISITED = 0,
    STATE_OPEN,
    STATE_VISITED,
    STATE_CURRENT,
    STATE_PATH
} CellState;

typedef struct {
    int r, c, dist;
} Node;

typedef struct {
    const char *name;
    const char *subtitle;
    char grid[ROWS][COLS];
    int sr, sc, er, ec;
} Map;

typedef struct {
    bool found;
    int steps;
    int total_cost;
    int visited_count;
} RunResult;

typedef struct {
    char lines[LOG_LINES][96];
    int count;
} TraceLog;

/* ======================== Terminal Management ======================== */

static volatile sig_atomic_t g_sig_quit = 0;

static void handle_signal(int sig) {
    (void)sig;
    g_sig_quit = 1;
}

#ifdef _WIN32
static DWORD g_orig_out_mode = 0;
static bool g_term_init = false;

static bool stdin_is_tty(void)  { return _isatty(0) != 0; }
static bool stdout_is_tty(void) { return _isatty(1) != 0; }

static void term_enable_ansi(void) {
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    if (hOut != INVALID_HANDLE_VALUE && GetConsoleMode(hOut, &g_orig_out_mode)) {
        SetConsoleMode(hOut, g_orig_out_mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
        g_term_init = true;
    }
}

static void term_restore(void) {
    if (stdout_is_tty()) { fputs(ANSI_SHOW_C ANSI_RESET, stdout); fflush(stdout); }
    if (g_term_init) {
        HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
        if (hOut != INVALID_HANDLE_VALUE) SetConsoleMode(hOut, g_orig_out_mode);
        g_term_init = false;
    }
}

static void term_init_raw(void) {
    term_enable_ansi();
    if (stdout_is_tty()) { fputs(ANSI_HIDE_C, stdout); fflush(stdout); }
}

static int poll_key_ms(int timeout_ms) {
    if (!stdin_is_tty()) {
        if (timeout_ms > 0) Sleep((DWORD)timeout_ms);
        return -1;
    }
    int waited = 0;
    do {
        if (_kbhit()) {
            int ch = _getch();
            if (ch == 0 || ch == 224) { (void)_getch(); continue; }
            return ch;
        }
        if (timeout_ms >= 0 && waited >= timeout_ms) break;
        Sleep(10);
        waited += 10;
    } while (!g_sig_quit);
    return -1;
}
#else
static struct termios g_orig_term;
static bool g_term_raw = false;

static bool stdin_is_tty(void)  { return isatty(STDIN_FILENO) != 0; }
static bool stdout_is_tty(void) { return isatty(STDOUT_FILENO) != 0; }
static void term_enable_ansi(void) {}

static void term_restore(void) {
    if (g_term_raw) { tcsetattr(STDIN_FILENO, TCSAFLUSH, &g_orig_term); g_term_raw = false; }
    if (stdout_is_tty()) { fputs(ANSI_SHOW_C ANSI_RESET, stdout); fflush(stdout); }
}

static void term_init_raw(void) {
    if (!stdin_is_tty() || g_term_raw) return;
    if (tcgetattr(STDIN_FILENO, &g_orig_term) == 0) {
        struct termios raw = g_orig_term;
        raw.c_lflag &= (tcflag_t)~(ICANON | ECHO);
        raw.c_cc[VMIN] = 0;
        raw.c_cc[VTIME] = 0;
        if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw) == 0) g_term_raw = true;
    }
    fputs(ANSI_HIDE_C, stdout);
    fflush(stdout);
}

static int poll_key_ms(int timeout_ms) {
    if (!stdin_is_tty()) {
        if (timeout_ms > 0) {
            struct timespec ts = { timeout_ms / 1000, (timeout_ms % 1000) * 1000000L };
            nanosleep(&ts, NULL);
        }
        return -1;
    }
    fd_set fds;
    FD_ZERO(&fds);
    FD_SET(STDIN_FILENO, &fds);
    struct timeval tv = { timeout_ms / 1000, (timeout_ms % 1000) * 1000 };
    int ret = select(STDIN_FILENO + 1, &fds, NULL, NULL, timeout_ms < 0 ? NULL : &tv);
    if (ret > 0 && FD_ISSET(STDIN_FILENO, &fds)) {
        unsigned char ch = 0;
        if (read(STDIN_FILENO, &ch, 1) == 1) return (int)ch;
    }
    return -1;
}
#endif

/* ======================== 2 Preset Maps ======================== */

static const char *MAP_MUD_TRAP[ROWS] = {
    "###################",
    "#.................#",
    "#.###############.#",
    "#.#.............#.#",
    "#.#.###########.#.#",
    "#...#.........#...#",
    "#S..~~~~~~~~~~~..E#",
    "#...#.........#...#",
    "#.#.###########.#.#",
    "#.#.............#.#",
    "#.###############.#",
    "#.................#",
    "###################"
};

static const char *MAP_WEIGHTED_MAZE[ROWS] = {
    "###################",
    "#S..#.....~...#...#",
    "###.#.###.###.#.#.#",
    "#...#...#...#...#.#",
    "#.#####.###.#####.#",
    "#.#~~~..#...~...#.#",
    "#.#.###.#.#####.#.#",
    "#...#...#.#...#...#",
    "###.#.###.#.#.###.#",
    "#...~.....#.#.....#",
    "#.#########.#####.#",
    "#.........~......E#",
    "###################"
};

static void load_map(Map *m, int map_id) {
    const char **rows = (map_id == 2) ? MAP_WEIGHTED_MAZE : MAP_MUD_TRAP;
    m->name = (map_id == 2) ? "Peta 2: Labirin Berbobot" : "Peta 1: Jebakan Lumpur";
    m->subtitle = (map_id == 2)
        ? "Lorong bercabang dengan lumpur (cost=5) & jalan bersih (cost=1)"
        : "Jalan lurus penuh lumpur (cost=60), Dijkstra memutar lewat jalur murah (cost=22)";

    for (int r = 0; r < ROWS; r++) {
        assert(strlen(rows[r]) == COLS);
        for (int c = 0; c < COLS; c++) {
            char ch = rows[r][c];
            m->grid[r][c] = ch;
            if (ch == 'S') { m->sr = r; m->sc = c; }
            if (ch == 'E') { m->er = r; m->ec = c; }
        }
    }
}

static int cell_cost(char ch) { return (ch == '~') ? COST_MUD : COST_OPEN; }

static void trace_push(TraceLog *log, const char *msg) {
    if (log->count < LOG_LINES) {
        snprintf(log->lines[log->count++], sizeof(log->lines[0]), "%s", msg);
    } else {
        for (int i = 0; i < LOG_LINES - 1; i++)
            memcpy(log->lines[i], log->lines[i + 1], sizeof(log->lines[0]));
        snprintf(log->lines[LOG_LINES - 1], sizeof(log->lines[0]), "%s", msg);
    }
}

/* ======================== Renderer ======================== */

static void render_cell(char *buf, size_t *pos, size_t cap, char ch, CellState st) {
    const char *tok;
    if (ch == 'S')                  tok = BG_GREEN ANSI_BOLD "S " ANSI_RESET;
    else if (ch == 'E')             tok = BG_RED ANSI_BOLD "E " ANSI_RESET;
    else if (ch == '#')             tok = BG_GRAY "##" ANSI_RESET;
    else if (st == STATE_PATH)      tok = (ch == '~') ? (BG_MAGENTA ANSI_BOLD "*~" ANSI_RESET)
                                                      : (BG_MAGENTA ANSI_BOLD "**" ANSI_RESET);
    else if (st == STATE_CURRENT)   tok = BG_YELLOW ANSI_BOLD "@@" ANSI_RESET;
    else if (st == STATE_OPEN)      tok = (ch == '~') ? (BG_CYAN "~ " ANSI_RESET)
                                                      : (BG_CYAN "+ " ANSI_RESET);
    else if (st == STATE_VISITED)   tok = (ch == '~') ? (BG_BLUE "~ " ANSI_RESET)
                                                      : (FG_BLUE "::" ANSI_RESET);
    else                            tok = (ch == '~') ? (BG_BROWN "~~" ANSI_RESET)
                                                      : (FG_GRAY ". " ANSI_RESET);

    int n = snprintf(buf + *pos, cap - *pos, "%s", tok);
    if (n > 0 && *pos + (size_t)n < cap) *pos += (size_t)n;
}

static void render_frame(const Map *map, CellState state[ROWS][COLS],
                         Node cur, int visited_cnt, int open_cnt,
                         const Node top4[], int top4_cnt, const TraceLog *log,
                         bool paused, int delay_ms, bool in_place,
                         bool finished, RunResult res) {
    static char buf[32768];
    size_t pos = 0, cap = sizeof(buf);
    #define APPEND(...) do { \
        int _n = snprintf(buf + pos, cap - pos, __VA_ARGS__); \
        if (_n > 0 && pos + (size_t)_n < cap) pos += (size_t)_n; \
    } while (0)

    APPEND("%s", in_place ? ANSI_HOME : "\n");
    APPEND(ANSI_BOLD FG_CYAN "=== DIJKSTRA PATHFINDING VISUALIZER (C / LINUX) ===" ANSI_RESET
           "  %s" ANSI_EOL "\n", map->name);
    APPEND(FG_GRAY "%s" ANSI_RESET ANSI_EOL "\n", map->subtitle);

    char panel[15][160];
    for (int i = 0; i < 15; i++) panel[i][0] = '\0';

    char terr = map->grid[cur.r][cur.c];
    const char *tname = (terr == '~') ? "Lumpur" : (terr == 'S' ? "Start" : (terr == 'E' ? "Goal" : "Jalan"));

    snprintf(panel[0], sizeof(panel[0]), ANSI_BOLD FG_YELLOW "[ INSPEKTOR CARA KERJA DIJKSTRA ]" ANSI_RESET);
    snprintf(panel[1], sizeof(panel[1]), "Aturan   : " FG_CYAN "Pilih node dist[][] terkecil" ANSI_RESET);
    snprintf(panel[2], sizeof(panel[2]), "Aktif    : " FG_YELLOW "(%2d,%2d)" ANSI_RESET " [%s, cost=%d]",
             cur.r, cur.c, tname, cell_cost(terr));
    snprintf(panel[3], sizeof(panel[3]), "Jarak    : dist = " ANSI_BOLD "%d" ANSI_RESET, cur.dist);
    snprintf(panel[4], sizeof(panel[4]), "Metrik   : Visited=%-3d  Open=%-3d", visited_cnt, open_cnt);
    snprintf(panel[5], sizeof(panel[5]), ANSI_BOLD FG_CYAN "-- Top %d Open Node (dist terkecil) --" ANSI_RESET, top4_cnt);

    for (int i = 0; i < 4; i++) {
        if (i < top4_cnt) {
            snprintf(panel[6 + i], sizeof(panel[6 + i]), " %d. (%2d,%2d)  dist = %d",
                     i + 1, top4[i].r, top4[i].c, top4[i].dist);
        } else {
            snprintf(panel[6 + i], sizeof(panel[6 + i]), FG_GRAY " %d. (kosong)" ANSI_RESET, i + 1);
        }
    }

    snprintf(panel[10], sizeof(panel[10]), ANSI_BOLD FG_GREEN "-- Trace Operasi Terbaru --" ANSI_RESET);
    for (int i = 0; i < LOG_LINES; i++) {
        snprintf(panel[11 + i], sizeof(panel[11 + i]), " %s", (i < log->count) ? log->lines[i] : "");
    }

    APPEND("+"); for (int c = 0; c < COLS * 2; c++) APPEND("-"); APPEND("+  %s" ANSI_EOL "\n", panel[0]);
    for (int r = 0; r < ROWS; r++) {
        APPEND("|");
        for (int c = 0; c < COLS; c++) render_cell(buf, &pos, cap, map->grid[r][c], state[r][c]);
        APPEND("|  %s" ANSI_EOL "\n", panel[r + 1]);
    }
    APPEND("+"); for (int c = 0; c < COLS * 2; c++) APPEND("-"); APPEND("+  %s" ANSI_EOL "\n", panel[14]);

    APPEND("Legenda: " BG_GREEN "S " ANSI_RESET "Start " BG_RED "E " ANSI_RESET "Goal "
           BG_GRAY "##" ANSI_RESET "Tembok " BG_BROWN "~~" ANSI_RESET "Lumpur(5) "
           BG_CYAN "+ " ANSI_RESET "Open " FG_BLUE "::" ANSI_RESET "Visited "
           BG_YELLOW "@@" ANSI_RESET "Aktif " BG_MAGENTA "**" ANSI_RESET "Jalur" ANSI_EOL "\n");

    if (finished) {
        if (res.found) {
            APPEND(ANSI_BOLD FG_GREEN "SELESAI! Jalur optimal: %d langkah | Total Cost = %d | Node dikunjungi = %d"
                   ANSI_RESET ANSI_EOL "\n", res.steps, res.total_cost, res.visited_count);
        } else {
            APPEND(ANSI_BOLD FG_RED "SELESAI! Tidak ada jalur menuju E." ANSI_RESET ANSI_EOL "\n");
        }
    } else {
        APPEND("Kontrol: " ANSI_BOLD "[Space]" ANSI_RESET " %s  " ANSI_BOLD "[N]" ANSI_RESET " Step  "
               ANSI_BOLD "[+/-]" ANSI_RESET " Speed(%dms)  " ANSI_BOLD "[S]" ANSI_RESET " Skip  "
               ANSI_BOLD "[Q]" ANSI_RESET " Quit" ANSI_EOL "\n",
               paused ? (FG_YELLOW "PAUSED " ANSI_RESET) : (FG_GREEN "PLAYING" ANSI_RESET), delay_ms);
    }

    #undef APPEND
    fwrite(buf, 1, pos, stdout);
    fflush(stdout);
}

/* ======================== Core Dijkstra (O(V^2) Array Scan) ======================== */

/* ponytail: O(V^2) direct scan on 13x19=247 cells; swap for Min-Heap if grid grows > 10k cells */
static int collect_top_open(bool visited[ROWS][COLS], int dist[ROWS][COLS], Node out[], int k) {
    int count = 0;
    while (count < k) {
        Node best = { -1, -1, INT_MAX };
        for (int r = 0; r < ROWS; r++) {
            for (int c = 0; c < COLS; c++) {
                if (visited[r][c] || dist[r][c] == INT_MAX) continue;
                bool dup = false;
                for (int u = 0; u < count; u++) {
                    if (out[u].r == r && out[u].c == c) { dup = true; break; }
                }
                if (!dup && dist[r][c] < best.dist) best = (Node){ r, c, dist[r][c] };
            }
        }
        if (best.r == -1) break;
        out[count++] = best;
    }
    return count;
}

static RunResult run_dijkstra(const Map *map, bool animate, bool silent, int delay_ms) {
    CellState state[ROWS][COLS];
    bool visited[ROWS][COLS];
    int dist[ROWS][COLS];
    int parent_r[ROWS][COLS], parent_c[ROWS][COLS];

    for (int r = 0; r < ROWS; r++) {
        for (int c = 0; c < COLS; c++) {
            state[r][c] = STATE_UNVISITED;
            visited[r][c] = false;
            dist[r][c] = INT_MAX;
            parent_r[r][c] = parent_c[r][c] = -1;
        }
    }

    dist[map->sr][map->sc] = 0;
    state[map->sr][map->sc] = STATE_OPEN;

    TraceLog log = { .count = 0 };
    trace_push(&log, "INIT: set dist[S] = 0");

    RunResult res = { false, 0, 0, 0 };
    Node cur = { map->sr, map->sc, 0 };
    bool paused = false, skip_anim = !animate;
    const int dr[4] = {-1, 0, 1, 0}, dc[4] = {0, 1, 0, -1};

    if (!skip_anim) { fputs(ANSI_CLEAR, stdout); fflush(stdout); }

    while (!g_sig_quit) {
        /* 1. Pick unvisited node with minimum dist[r][c] */
        Node best = { -1, -1, INT_MAX };
        for (int r = 0; r < ROWS; r++) {
            for (int c = 0; c < COLS; c++) {
                if (!visited[r][c] && dist[r][c] < best.dist) {
                    best = (Node){ r, c, dist[r][c] };
                }
            }
        }
        if (best.r == -1) break;

        cur = best;
        visited[cur.r][cur.c] = true;
        state[cur.r][cur.c] = STATE_CURRENT;
        res.visited_count++;

        char msg[96];
        snprintf(msg, sizeof(msg), "PICK (%d,%d) dist=%d", cur.r, cur.c, cur.dist);
        trace_push(&log, msg);

        if (cur.r == map->er && cur.c == map->ec) {
            res.found = true;
            trace_push(&log, "GOAL E DITEMUKAN! Rekonstruksi jalur...");
            break;
        }

        /* 2. Relax 4-connected neighbors */
        for (int i = 0; i < 4; i++) {
            int nr = cur.r + dr[i], nc = cur.c + dc[i];
            if (nr < 0 || nr >= ROWS || nc < 0 || nc >= COLS) continue;
            if (map->grid[nr][nc] == '#' || visited[nr][nc]) continue;

            int w = cell_cost(map->grid[nr][nc]);
            int nd = cur.dist + w;
            if (nd < dist[nr][nc]) {
                dist[nr][nc] = nd;
                parent_r[nr][nc] = cur.r;
                parent_c[nr][nc] = cur.c;
                state[nr][nc] = STATE_OPEN;
                snprintf(msg, sizeof(msg), "RELAX (%d,%d) +%d -> dist=%d", nr, nc, w, nd);
                trace_push(&log, msg);
            }
        }

        /* 3. Render live animation & poll keyboard controls */
        if (!skip_anim) {
            int open_cnt = 0;
            for (int r = 0; r < ROWS; r++)
                for (int c = 0; c < COLS; c++)
                    if (state[r][c] == STATE_OPEN) open_cnt++;

            Node top4[4];
            int top4_cnt = collect_top_open(visited, dist, top4, 4);
            bool step_once = false;

            do {
                render_frame(map, state, cur, res.visited_count, open_cnt,
                             top4, top4_cnt, &log, paused, delay_ms, true, false, res);
                int key = poll_key_ms(paused ? 100 : delay_ms);
                step_once = false;
                if (key == ' ') paused = !paused;
                else if (key == 'n' || key == 'N' || key == '\n' || key == '\r') { paused = true; step_once = true; }
                else if (key == '+' || key == '=') { delay_ms = (delay_ms > 20) ? delay_ms - 15 : 5; }
                else if (key == '-' || key == '_') { if (delay_ms < 500) delay_ms += 20; }
                else if (key == 's' || key == 'S') { skip_anim = true; paused = false; }
                else if (key == 'q' || key == 'Q') { g_sig_quit = 1; return res; }
            } while (paused && !step_once && !g_sig_quit);
        }

        state[cur.r][cur.c] = STATE_VISITED;
    }

    if (g_sig_quit) return res;

    /* 4. Reconstruct optimal path from E back to S */
    if (res.found) {
        int r = map->er, c = map->ec;
        while (!(r == map->sr && c == map->sc)) {
            state[r][c] = STATE_PATH;
            res.total_cost += cell_cost(map->grid[r][c]);
            res.steps++;
            int pr = parent_r[r][c], pc = parent_c[r][c];
            assert(pr >= 0 && pc >= 0);
            r = pr; c = pc;
        }
        state[map->sr][map->sc] = STATE_PATH;
    }

    if (!silent) {
        Node empty[4];
        render_frame(map, state, cur, res.visited_count, 0,
                     empty, 0, &log, false, delay_ms, animate, true, res);
    }
    return res;
}

/* ======================== Self-Test & Main ======================== */

static void run_self_tests(void) {
    Map m1, m2;
    load_map(&m1, 1);
    load_map(&m2, 2);

    RunResult r1 = run_dijkstra(&m1, false, true, 0);
    assert(r1.found && r1.steps == 22 && r1.total_cost == 22);

    RunResult r2 = run_dijkstra(&m2, false, true, 0);
    assert(r2.found && r2.steps == 34 && r2.total_cost == 38);

    printf(ANSI_BOLD FG_GREEN "[PASS]" ANSI_RESET
           " Dijkstra terverifikasi: Peta 1 (steps=%d, cost=%d) | Peta 2 (steps=%d, cost=%d).\n",
           r1.steps, r1.total_cost, r2.steps, r2.total_cost);
}

int main(int argc, char **argv) {
    int map_id = 0;
    int delay_ms = 45;
    bool animate = true;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            printf("Pemakaian: %s [--map 1|2] [--no-anim] [--test]\n", argv[0]);
            return 0;
        } else if (strcmp(argv[i], "--test") == 0) {
            run_self_tests();
            return 0;
        } else if (strcmp(argv[i], "--no-anim") == 0) {
            animate = false;
        } else if (strcmp(argv[i], "--map") == 0 && i + 1 < argc) {
            map_id = atoi(argv[++i]);
        } else {
            fprintf(stderr, "Argumen tidak dikenal: %s (gunakan --help)\n", argv[i]);
            return 1;
        }
    }

    atexit(term_restore);
    term_enable_ansi();
#ifdef _WIN32
    signal(SIGINT, handle_signal);
    signal(SIGTERM, handle_signal);
#else
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_signal;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
#endif

    if (map_id < 1 || map_id > 2) {
        if (stdin_is_tty()) {
            fputs(ANSI_CLEAR, stdout);
            printf(ANSI_BOLD FG_CYAN "=== DIJKSTRA PATHFINDING VISUALIZER ===\n" ANSI_RESET);
            printf("Terrain: jalan '.' (cost=1) | lumpur '~' (cost=5)\n\n");
            printf("  1. Jebakan Lumpur   (Dijkstra hindari lumpur, pilih rute memutar)\n");
            printf("  2. Labirin Berbobot (Dijkstra cari rute termurah di labirin)\n\n");
            printf("Pilih peta (1-2) [1]: ");
            fflush(stdout);
            char line[32];
            map_id = (fgets(line, sizeof(line), stdin) && atoi(line) == 2) ? 2 : 1;
        } else {
            map_id = 1;
        }
    }

    Map map;
    load_map(&map, map_id);
    if (animate) term_init_raw();
    run_dijkstra(&map, animate, false, delay_ms);
    term_restore();
    return 0;
}
