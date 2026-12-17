#include "header.h"
#if defined(__unix__) || defined(__APPLE__)
#include <sys/ioctl.h>
#endif
#define TILE_EMPTY 0
#define TILE_WALL 1
#define TILE_EVENT 2

/* quest.c の関数・状態配列を利用するための前方宣言 */
extern int quest_status[];
int quest(int quest_id);

static char g_next_map_name[256] = "";
static int g_next_spawn_id = 0;
static int g_has_next_map = 0;
static int g_inside_enter_map = 0;
static int g_active_map_x = 0;
static int g_active_map_y = 0;
static int g_resume_position_pending = 0;
static char g_resume_map_name[256] = "";
static int g_resume_map_x = 0;
static int g_resume_map_y = 0;

static int is_same_map_name(const char* a, const char* b) {
    const char* p_a = a;
    const char* p_b = b;

    if (a == NULL || b == NULL)
        return 0;
    if (strcmp(a, b) == 0)
        return 1;

    if (strncmp(p_a, "map/", 4) == 0 || strncmp(p_a, "map\\", 4) == 0)
        p_a += 4;
    else if (strncmp(p_a, "map_data/", 9) == 0 || strncmp(p_a, "map_data\\", 9) == 0)
        p_a += 9;

    if (strncmp(p_b, "map/", 4) == 0 || strncmp(p_b, "map\\", 4) == 0)
        p_b += 4;
    else if (strncmp(p_b, "map_data/", 9) == 0 || strncmp(p_b, "map_data\\", 9) == 0)
        p_b += 9;

    return strcmp(p_a, p_b) == 0;
}

static void request_map_transition(const char* next_map, int spawn_id) {
    strncpy(g_next_map_name, next_map, sizeof(g_next_map_name) - 1);
    g_next_map_name[sizeof(g_next_map_name) - 1] = '\0';
    g_next_spawn_id = spawn_id;
    g_has_next_map = 1;
}

#define MAX_EVENT_DESCS 32
#define MAX_DESC_LEN 128

typedef struct {
    int width;
    int height;
    int** grid;
    char** event_id;
    int player_x;
    int player_y;
    char current_map_name[256];
    char event_descs[MAX_EVENT_DESCS][MAX_DESC_LEN];
    int event_desc_count;
} Map;

typedef struct {
    int id;
    int parent_id;
    int child_id;
    char name[64];
    int hp_heal;
    int mp_heal;
} MapItemData;

typedef struct {
    int id;
    char name[64];
    int mp_cost;
    char power[32];
} MapSkillData;

/* 引数: x = コンソールの横位置、y = コンソールの縦位置 */
static void set_cursor_pos(int x, int y) {
#ifdef _WIN32
    COORD coord;
    coord.X = (SHORT)x;
    coord.Y = (SHORT)y;
    SetConsoleCursorPosition(GetStdHandle(STD_OUTPUT_HANDLE), coord);
#else
    printf("\033[%d;%dH", y + 1, x + 1);
#endif
}

static void clear_pending_map_input(void) {
#ifdef _WIN32
    HANDLE input = GetStdHandle(STD_INPUT_HANDLE);

    while ((GetAsyncKeyState('W') & 0x8000) || (GetAsyncKeyState('A') & 0x8000) || (GetAsyncKeyState('S') & 0x8000) ||
           (GetAsyncKeyState('D') & 0x8000)) {
        Sleep(10);
    }
    if (input == INVALID_HANDLE_VALUE || !FlushConsoleInputBuffer(input)) {
        log_error("MAP", "failed to clear console input buffer (error=%lu)", (unsigned long)GetLastError());
    }
#endif
}

void set_cursor_visible(int visible) {
#ifdef _WIN32
    CONSOLE_CURSOR_INFO cursor_info;
    HANDLE console = GetStdHandle(STD_OUTPUT_HANDLE);

    if (GetConsoleCursorInfo(console, &cursor_info)) {
        cursor_info.bVisible = visible ? TRUE : FALSE;
        SetConsoleCursorInfo(console, &cursor_info);
    }
#else
    printf("\033[?25%c", visible ? 'h' : 'l');
    fflush(stdout);
#endif
}

static int read_map_key(void) {
#ifdef _WIN32
    return _getch();
#else
    struct termios original, raw;
    int key;

    if (tcgetattr(STDIN_FILENO, &original) == -1) {
        perror("tcgetattr");
        return getchar();
    }
    raw = original;
    raw.c_lflag &= (tcflag_t) ~(ICANON | ECHO);
    if (tcsetattr(STDIN_FILENO, TCSANOW, &raw) == -1) {
        perror("tcsetattr");
        return getchar();
    }
    key = getchar();
    if (tcsetattr(STDIN_FILENO, TCSANOW, &original) == -1) {
        perror("tcsetattr");
        return EOF;
    }
    return key;
#endif
}

static int ask_yes_no(const char* prompt, char default_on_eof) {
    char ans;
    do {
        printf("%s", prompt);
        if (scanf(" %c", &ans) != 1) {
            wait_for_input_line();
            ans = default_on_eof;
        } else {
            wait_for_input_line();
        }
    } while (ans != 'y' && ans != 'Y' && ans != 'n' && ans != 'N');

    return (ans == 'y' || ans == 'Y');
}

static int is_event_symbol(char ch) {
    return ((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z'));
}

static int is_map_wall_at(const unsigned char* p) {
    return p[0] == '#' || (p[0] == 0xEF && p[1] == 0xBC && p[2] == 0x83) || (p[0] == 0x81 && p[1] == 0x97);
}

static int is_map_data_line(const char* line) {
    const unsigned char* p = (const unsigned char*)line;

    while (*p) {
        if (is_map_wall_at(p))
            return 1;
        if (p[0] >= 0xF0)
            p += 4;
        else if (p[0] >= 0xE0)
            p += 3;
        else if (p[0] >= 0xC0 || (p[0] >= 0x81 && p[0] <= 0xFC))
            p += 2;
        else
            p++;
    }
    return 0;
}

static int map_cell_count(const char* line) {
    const unsigned char* p = (const unsigned char*)line;
    int count = 0;

    while (*p) {
        if ((p[0] == 0xEF && p[1] == 0xBC && p[2] == 0x83) || (p[0] == 0xE3 && p[1] == 0x83 && p[2] == 0xBB))
            p += 3;
        else if ((p[0] == 0x81 && (p[1] == 0x97 || p[1] == 0x45)) || (p[0] >= 0xE0 && p[0] <= 0xEF))
            p += 2 + (p[0] >= 0xE0 && p[0] <= 0xEF);
        else if (p[0] >= 0xF0)
            p += 4;
        else if (p[0] >= 0xC0 || (p[0] >= 0x81 && p[0] <= 0xFC))
            p += 2;
        else
            p++;
        count++;
    }
    return count;
}

static char next_map_cell(const unsigned char** cursor) {
    const unsigned char* p = *cursor;
    char cell;

    if (p[0] == '#') {
        cell = '#';
        p++;
    } else if ((p[0] == 0xEF && p[1] == 0xBC && p[2] == 0x83) || (p[0] == 0x81 && p[1] == 0x97)) {
        cell = '#';
        p += p[0] == 0x81 ? 2 : 3;
    } else if ((p[0] == 0xE3 && p[1] == 0x83 && p[2] == 0xBB) || (p[0] == 0x81 && p[1] == 0x45)) {
        cell = '.';
        p += p[0] == 0x81 ? 2 : 3;
    } else if (p[0] >= 0xF0) {
        cell = '.';
        p += 4;
    } else if (p[0] >= 0xE0) {
        cell = '.';
        p += 3;
    } else if (p[0] >= 0xC0 || (p[0] >= 0x81 && p[0] <= 0xFC)) {
        cell = '.';
        p += 2;
    } else {
        cell = (char)*p++;
    }

    *cursor = p;
    return cell;
}

/* 引数: map = 確保対象のマップ、width/height = マップの幅と高さ */
static int allocate_map(Map* map, int width, int height) {
    int y, i;
    map->width = width;
    map->height = height;

    map->grid = (int**)malloc(sizeof(int*) * height);
    map->event_id = (char**)malloc(sizeof(char*) * height);
    if (!map->grid || !map->event_id) {
        log_error("MAP", "failed to allocate map arrays (%dx%d)", width, height);
        return 0;
    }

    for (y = 0; y < height; y++) {
        map->grid[y] = (int*)malloc(sizeof(int) * width);
        map->event_id[y] = (char*)malloc(sizeof(char) * width);
        if (!map->grid[y] || !map->event_id[y]) {
            for (i = 0; i < y; i++) {
                free(map->grid[i]);
                free(map->event_id[i]);
            }
            free(map->grid);
            free(map->event_id);
            log_error("MAP", "failed to allocate map row %d (%dx%d)", y, width, height);
            return 0;
        }
        memset(map->grid[y], 0, sizeof(int) * width);
        memset(map->event_id[y], 0, sizeof(char) * width);
    }
    return 1;
}

static void free_map(Map* map) {
    int y;
    if (map->grid) {
        for (y = 0; y < map->height; y++)
            if (map->grid[y])
                free(map->grid[y]);
        free(map->grid);
        map->grid = NULL;
    }
    if (map->event_id) {
        for (y = 0; y < map->height; y++)
            if (map->event_id[y])
                free(map->event_id[y]);
        free(map->event_id);
        map->event_id = NULL;
    }
}

/* 引数: item_id = CSVのアイテムID、out_item = 読み込み先 */
static int load_map_item_info(int item_id, MapItemData* out_item) {
    FILE* fp = fopen("アイテム.csv", "r");
    char line[256], *token;
    if (fp == NULL)
        return 0;
    fgets(line, sizeof(line), fp);

    while (fgets(line, sizeof(line), fp) != NULL) {
        line[strcspn(line, "\r\n")] = '\0';
        token = strtok(line, ",");
        if (token && atoi(token) == item_id) {
            out_item->id = item_id;
            token = strtok(NULL, ",");
            if (token)
                out_item->parent_id = atoi(token);
            token = strtok(NULL, ",");
            if (token)
                out_item->child_id = atoi(token);
            token = strtok(NULL, ",");
            if (token)
                strcpy(out_item->name, token);
            token = strtok(NULL, ",");
            if (token)
                out_item->hp_heal = atoi(token);
            token = strtok(NULL, ",");
            if (token)
                out_item->mp_heal = atoi(token);
            fclose(fp);
            return 1;
        }
    }
    fclose(fp);
    return 0;
}

static int load_map_skill_info(int skill_id, MapSkillData* out_skill) {
    FILE* fp = open_csv_file("技一覧.csv");
    char line[512], *token;
    if (fp == NULL)
        return 0;
    if (!read_csv_header(fp, "技一覧.csv", line, sizeof(line)))
        return 0;

    while (fgets(line, sizeof(line), fp) != NULL) {
        line[strcspn(line, "\r\n")] = '\0';
        token = strtok(line, ",");
        if (token && atoi(token) == skill_id) {
            out_skill->id = skill_id;
            (void)strtok(NULL, ","); /* parent_id */
            (void)strtok(NULL, ","); /* child_id */
            token = strtok(NULL, ",");
            if (token) {
                strncpy(out_skill->name, token, sizeof(out_skill->name) - 1);
                out_skill->name[sizeof(out_skill->name) - 1] = '\0';
            }
            token = strtok(NULL, ",");
            out_skill->mp_cost = token ? atoi(token) : 0;
            token = strtok(NULL, ",");
            if (token) {
                strncpy(out_skill->power, token, sizeof(out_skill->power) - 1);
                out_skill->power[sizeof(out_skill->power) - 1] = '\0';
            } else {
                out_skill->power[0] = '\0';
            }
            fclose(fp);
            return 1;
        }
    }
    fclose(fp);
    return 0;
}

static void open_magic_shop(const char* shop_title, const int skill_ids[], const int prices[], int count) {
    MapSkillData skills[32];
    int valid_indices[32];
    int valid_count = 0;
    int i, choice;

    for (i = 0; i < count && valid_count < 32; i++) {
        if (load_map_skill_info(skill_ids[i], &skills[valid_count])) {
            valid_indices[valid_count] = i;
            valid_count++;
        }
    }
    if (valid_count == 0)
        return;

    cls();
    echof("いらっしゃいませ！\n%sへようこそ\n", shop_title);
    while (1) {
        cls();
        printf("==============================================================="
               "=======\n");
        printf("                  %s (所持金: %d G)\n", shop_title, money);
        printf("==============================================================="
               "=======\n");
        printf("  No. | %-22s | %-8s | %-6s | %-10s\n", "魔法・特技名", "価格", "消費MP", "状態");
        printf("------+------------------------+----------+--------+-----------"
               "-\n");
        for (i = 0; i < valid_count; i++) {
            int price = prices[valid_indices[i]];
            printf("  %2d  | %-22s | %6d G | %6d | %-10s\n", i + 1, skills[i].name, price, skills[i].mp_cost,
                   can_magics[skills[i].id] ? "習得済み" : "未習得");
        }
        printf("   0  | 店を出る\n");
        printf("==============================================================="
               "=======\n");
        printf("購入する魔導書を選択してください > ");
        if (scanf("%d", &choice) != 1) {
            wait_for_input_line();
            continue;
        }
        wait_for_input_line();

        if (choice == 0)
            break;
        if (choice < 1 || choice > valid_count)
            continue;
        choice--;
        {
            int price = prices[valid_indices[choice]];
            if (can_magics[skills[choice].id]) {
                echof("\n既に習得しています！\n");
            } else if (money < price) {
                echof("\nお金が足りません！\n");
            } else {
                money -= price;
                can_magics[skills[choice].id] = 1;
                play_se("get_item.mp3");
                echof("\n%s を習得しました！\n", skills[choice].name);
            }
        }
    }
    cls();
}

static void prompt_save_on_map(const char* prompt, const char* map_name) {
    if (ask_yes_no(prompt, 'n')) {
        if (save(1, (char*)map_name) == 0) {
            echof("セーブが完了しました！\n");
        } else {
            echof("セーブに失敗しました。\n");
        }
    }
}

static void heal_and_save_spot(const char* place_name, const char* map_name) {
    cls();
    echof("%sで体を休めた！\n", place_name);
    player_rest_hp = player_max_hp;
    player_rest_mp = player_max_mp;
    echof("HPとMPが全回復しました！（HP:%d/%d MP:%d/%d）\n", player_rest_hp, player_max_hp, player_rest_mp,
          player_max_mp);
    prompt_save_on_map("冒険の記録をセーブしますか？ (y/n)：", map_name);
    cls();
}

static void show_status_and_save(const char* map_name) {
    set_cursor_visible(1);
    cls();
    printf("==================================================\n");
    printf("  勇者: %s (%s)   Lv.%d   EXP: %d\n", name, call_name, player_level, player_exp);
    printf("  HP: %d / %d   MP: %d / %d   攻撃力: %d\n", player_rest_hp, player_max_hp, player_rest_mp, player_max_mp,
           sum_ap);
    printf("  所持金: %d G\n", money);
    printf("  所持カギ: 雷[%s] 炎[%s] 氷[%s]  聖剣[%s]\n", story_progress[SP_KEY_THUNDER] ? "済" : "未",
           story_progress[SP_KEY_FLAME] ? "済" : "未", story_progress[SP_KEY_ICE] ? "済" : "未",
           story_progress[SP_GOT_SACRED_SWORD] ? "済" : "未");
    printf("==================================================\n");
    prompt_save_on_map("セーブしますか？ (y/n)：", map_name);
    cls();
}

static void use_map_item(void) {
    MapItemData items[100];
    int count = 0, i, choice, old_hp, old_mp;
    set_cursor_visible(1);
    cls();

    for (i = 1; i < 1000; i++) {
        if (can_item[i] >= 1) {
            MapItemData temp;
            if (load_map_item_info(i, &temp) && temp.parent_id >= 1 && temp.parent_id <= 3 &&
                (temp.hp_heal > 0 || temp.mp_heal > 0)) {
                items[count++] = temp;
                if (count >= 100)
                    break;
            }
        }
    }

    if (count == 0) {
        echof("\n移動中に使えるアイテムを持っていません！\n");
        cls();
        return;
    }

    printf("\n--- 移動用アイテム一覧 ---\n");
    for (i = 0; i < count; i++) {
        printf("%d. %s (所持数:%d) [回復 HP:%d / MP:%d]\n", i + 1, items[i].name, can_item[items[i].id],
               items[i].hp_heal, items[i].mp_heal);
    }
    printf("0. 戻る\n使用するアイテムを選択してください > ");

    if (scanf("%d", &choice) != 1) {
        wait_for_input_line();
        cls();
        return;
    }
    wait_for_input_line();
    if (choice <= 0 || choice > count) {
        cls();
        return;
    }

    choice--;
    old_hp = player_rest_hp;
    player_rest_hp += items[choice].hp_heal;
    if (player_rest_hp > player_max_hp)
        player_rest_hp = player_max_hp;
    old_mp = player_rest_mp;
    player_rest_mp += items[choice].mp_heal;
    if (player_rest_mp > player_max_mp)
        player_rest_mp = player_max_mp;
    echof("\n%s を使用した！ (HP:+%d / MP:+%d)\n", items[choice].name, player_rest_hp - old_hp,
          player_rest_mp - old_mp);
    can_item[items[choice].id]--;
    cls();
}

static void get_console_dimensions(int* columns, int* rows) {
#ifdef _WIN32
    CONSOLE_SCREEN_BUFFER_INFO info;
    HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE);

    if (GetConsoleScreenBufferInfo(output, &info)) {
        *columns = info.srWindow.Right - info.srWindow.Left + 1;
        *rows = info.srWindow.Bottom - info.srWindow.Top + 1;
        if (*columns > 0 && *rows > 0)
            return;
    }
#elif defined(__unix__) || defined(__APPLE__)
    struct winsize size;

    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &size) == 0 && size.ws_col > 0 && size.ws_row > 0) {
        *columns = size.ws_col;
        *rows = size.ws_row;
        return;
    }
#endif
    *columns = 80;
    *rows = 25;
}

void display_map(const Map* map) {
    static int previous_columns = 0;
    static int previous_rows = 0;
    char display_name[sizeof(map->current_map_name)];
    int x, y, i;
    int columns, rows, left, top, view_width, view_height;
    int show_view_range, remaining_rows, visible_descs;

    get_map_display_name(map->current_map_name, display_name, sizeof(display_name));

    get_console_dimensions(&columns, &rows);
    view_width = map->width < columns - 1 ? map->width : columns - 1;
    if (view_width < 1)
        view_width = 1;
    view_height = map->height;
    show_view_range = map->width > view_width || map->height > rows - 6;
    if (view_height > rows - 6)
        view_height = rows - 6;
    if (view_height < 1)
        view_height = 1;

    left = map->player_x - view_width / 2;
    if (left < 0)
        left = 0;
    if (left + view_width > map->width)
        left = map->width - view_width;
    top = map->player_y - view_height / 2;
    if (top < 0)
        top = 0;
    if (top + view_height > map->height)
        top = map->height - view_height;

    if (columns != previous_columns || rows != previous_rows) {
        cls();
        previous_columns = columns;
        previous_rows = rows;
    }
    set_cursor_pos(0, 0);

    printf("MAP: %s\n", display_name);
    printf("Lv.%d  HP:%d/%d  MP:%d/%d  ATK:%d  %dG\n", player_level, player_rest_hp, player_max_hp, player_rest_mp,
           player_max_mp, sum_ap, money);
    printf("---------------------------------------------\n");
    for (y = top; y < top + view_height; y++) {
        for (x = left; x < left + view_width; x++) {
            if (x == map->player_x && y == map->player_y)
                printf("@");
            else {
                switch (map->grid[y][x]) {
                case TILE_WALL:
                    printf("#");
                    break;
                case TILE_EVENT:
                    printf("%c", map->event_id[y][x]);
                    break;
                case TILE_EMPTY:
                default:
                    printf(" ");
                    break;
                }
            }
        }
        printf("\n");
    }
    printf("=============================================\n");

    if (show_view_range) {
        printf("View: x=%d-%d y=%d-%d\n", left + 1, left + view_width, top + 1, top + view_height);
    }

    remaining_rows = rows - (view_height + 5 + show_view_range);
    visible_descs = remaining_rows - 2;
    if (visible_descs > map->event_desc_count)
        visible_descs = map->event_desc_count;

    if (map->event_desc_count > 0 && remaining_rows >= 3) {
        printf("--- イベント一覧 ---\n");
        for (i = 0; i < visible_descs; i++)
            printf("%s\n", map->event_descs[i]);
        printf("--------------------\n");
    }
    printf("[W]:上 [S]:下 [A]:左 [D]:右 [Q]:道具 [E]:装備 [P]:状態・セーブ\n");
}

/* 引数: map = 出力先マップ、event_symbols/event_count =
 * イベント定義、event_descs = 説明文 */
static void generate_random_map(Map* map, const char event_symbols[], int event_count, const char* event_descs[]) {
    int x, y, i, width = 20, height = 10, rx, ry;
    if (!allocate_map(map, width, height)) {
        log_error("MAP", "failed to allocate random map (%dx%d)", width, height);
        return;
    }
    strcpy(map->current_map_name, "ランダムマップ");
    map->event_desc_count = 0;

    for (y = 0; y < height; y++) {
        for (x = 0; x < width; x++) {
            map->event_id[y][x] = '\0';
            if (x == 0 || x == width - 1 || y == 0 || y == height - 1)
                map->grid[y][x] = TILE_WALL;
            else
                map->grid[y][x] = (rand() % 100 < 15) ? TILE_WALL : TILE_EMPTY;
        }
    }

    map->player_x = 1;
    map->player_y = 1;
    map->grid[1][1] = TILE_EMPTY;

    for (i = 0; i < event_count; i++) {
        int attempts = 0;
        while (attempts < 100) {
            rx = rand() % (width - 2) + 1;
            ry = rand() % (height - 2) + 1;
            if ((rx != map->player_x || ry != map->player_y) && map->grid[ry][rx] == TILE_EMPTY) {
                map->grid[ry][rx] = TILE_EVENT;
                map->event_id[ry][rx] = event_symbols[i];
                if (event_descs[i] && map->event_desc_count < MAX_EVENT_DESCS) {
                    strncpy(map->event_descs[map->event_desc_count], event_descs[i], MAX_DESC_LEN - 1);
                    map->event_descs[map->event_desc_count][MAX_DESC_LEN - 1] = '\0';
                    map->event_desc_count++;
                }
                break;
            }
            attempts++;
        }
    }
}

/* 引数: map = 出力先マップ、filename = マップファイル、spawn_id = 開始位置 */
int load_map_from_file(Map* map, const char* filename, int spawn_id) {
    FILE* fp = fopen(filename, "r");
    char line[512], spawn_char = (char)('0' + spawn_id);
    int max_w = 0, h = 0, len, x, y = 0, is_map_part = 1;

    if (fp == NULL) {
        printf("Map error: cannot open map file '%s'.\n", filename);
        log_error("MAP", "cannot open map file %s", filename);
        return 0;
    }
    map->event_desc_count = 0;

    while (fgets(line, sizeof(line), fp) != NULL) {
        line[strcspn(line, "\r\n")] = '\0';
        len = map_cell_count(line);
        if (len > 0 && is_map_data_line(line)) {
            if (len > max_w)
                max_w = len;
            h++;
        } else if (h > 0) {
            break;
        }
    }

    if (ferror(fp)) {
        log_error("MAP", "failed while reading map file %s", filename);
        fclose(fp);
        return 0;
    }
    if (max_w == 0 || h == 0) {
        log_error("MAP", "map file %s contains no map data", filename);
        fclose(fp);
        return 0;
    }
    if (!allocate_map(map, max_w, h)) {
        log_error("MAP", "failed to allocate map for %s (%dx%d)", filename, max_w, h);
        fclose(fp);
        return 0;
    }

    strncpy(map->current_map_name, filename, sizeof(map->current_map_name) - 1);
    map->current_map_name[sizeof(map->current_map_name) - 1] = '\0';
    map->player_x = 1;
    map->player_y = 1;

    if (fseek(fp, 0, SEEK_SET) != 0) {
        log_error("MAP", "failed to seek map file %s", filename);
        free_map(map);
        fclose(fp);
        return 0;
    }
    while (fgets(line, sizeof(line), fp) != NULL) {
        line[strcspn(line, "\r\n")] = '\0';
        len = map_cell_count(line);

        if (is_map_part && y < h && len > 0 && is_map_data_line(line)) {
            const unsigned char* cursor = (const unsigned char*)line;
            for (x = 0; x < max_w; x++) {
                if (x < len) {
                    char ch = next_map_cell(&cursor);
                    map->event_id[y][x] = '\0';
                    if (ch == '#')
                        map->grid[y][x] = TILE_WALL;
                    else if (is_event_symbol(ch)) {
                        map->grid[y][x] = TILE_EVENT;
                        map->event_id[y][x] = ch;
                    } else {
                        map->grid[y][x] = TILE_EMPTY;
                        if (ch == spawn_char) {
                            map->player_x = x;
                            map->player_y = y;
                        }
                    }
                } else {
                    map->grid[y][x] = TILE_EMPTY;
                    map->event_id[y][x] = '\0';
                }
            }
            y++;
        } else {
            is_map_part = 0;
            if (len > 0 && map->event_desc_count < MAX_EVENT_DESCS) {
                strncpy(map->event_descs[map->event_desc_count], line, MAX_DESC_LEN - 1);
                map->event_descs[map->event_desc_count][MAX_DESC_LEN - 1] = '\0';
                map->event_desc_count++;
            }
        }
    }
    if (ferror(fp)) {
        log_error("MAP", "failed while parsing map file %s", filename);
        free_map(map);
        fclose(fp);
        return 0;
    }
    fclose(fp);
    return 1;
}

void set_map_resume_position(const char* map_name, int x, int y) {
    if (map_name == NULL || map_name[0] == '\0') {
        g_resume_position_pending = 0;
        return;
    }

    strncpy(g_resume_map_name, map_name, sizeof(g_resume_map_name) - 1);
    g_resume_map_name[sizeof(g_resume_map_name) - 1] = '\0';
    g_resume_map_x = x;
    g_resume_map_y = y;
    g_resume_position_pending = 1;
}

int get_current_map_position(int* out_x, int* out_y) {
    if (!is_currently_in_map || out_x == NULL || out_y == NULL)
        return -1;

    *out_x = g_active_map_x;
    *out_y = g_active_map_y;
    return 0;
}

static void apply_resume_position(Map* map) {
    int matches_map;

    if (!g_resume_position_pending)
        return;

    matches_map = is_same_map_name(g_resume_map_name, map->current_map_name);
    g_resume_position_pending = 0;
    if (matches_map && g_resume_map_x >= 0 && g_resume_map_x < map->width && g_resume_map_y >= 0 &&
        g_resume_map_y < map->height && map->grid[g_resume_map_y][g_resume_map_x] != TILE_WALL) {
        map->player_x = g_resume_map_x;
        map->player_y = g_resume_map_y;
    }
}

/* =========================================================================
 * イベント処理のテーブル駆動化 (重複分岐の解消)
 * ========================================================================= */

typedef struct {
    const char* map_name;
    int quest_id;
} MapQuestEntry;

/* マップ名とイベント記号 (J / K / L) から quest.json の quest_id を引く */
static int find_quest_id_for_event(const char* map_name, char symbol) {
    static const MapQuestEntry j_quests[] = {
        {MAP_FIRST_TO_SECOND, 1}, {MAP_SECOND_TO_THIRD_1, 5}, {MAP_FOURTH_TO_FIFTH_3, 8}};
    static const MapQuestEntry k_quests[] = {{MAP_FIRST_TO_SECOND, 2}, {MAP_SECOND_TO_THIRD_1, 6}};
    static const MapQuestEntry l_quests[] = {{MAP_FIRST_TO_SECOND, 3}, {MAP_SECOND_TO_THIRD_1, 9}};
    const MapQuestEntry* table = NULL;
    size_t count = 0, i;

    if (symbol == 'J') {
        table = j_quests;
        count = sizeof(j_quests) / sizeof(j_quests[0]);
    } else if (symbol == 'K') {
        table = k_quests;
        count = sizeof(k_quests) / sizeof(k_quests[0]);
    } else if (symbol == 'L') {
        table = l_quests;
        count = sizeof(l_quests) / sizeof(l_quests[0]);
    }

    for (i = 0; i < count; i++) {
        if (is_same_map_name(map_name, table[i].map_name)) {
            return table[i].quest_id;
        }
    }
    return -1;
}

/* 宝箱イベントの共通処理 */
static void handle_treasure_chest(int sp_flag, int weapon_id, int item_id, int item_count, const char* msg) {
    if (!story_progress[sp_flag]) {
        story_progress[sp_flag] = 1;
        play_se("get_item.mp3");
        if (weapon_id > 0)
            can_weapon[weapon_id] = 1;
        if (item_id > 0 && item_count > 0)
            can_item[item_id] += item_count;
        echof("%s", msg);
    } else {
        echof("宝箱は空っぽだ。\n");
    }
}

/* 引数: symbol = イベント記号、map_name = 現在のマップファイル名 */
static int handle_event_point(char symbol, const char* map_name) {
    set_cursor_visible(1);
    cls();
    switch (symbol) {
    case 'B': // お母さんと出会うイベント
        echof("お母さんと出会った！\n");
        if (ask_yes_no("バトルの練習をしておく？ y/n：", 'n')) {
            play_bgm("battle.mp3");
            battle(20);
            play_bgm("set_up.mp3");
        } else {
            echof("そう…\n");
        }
        echof("「無理せず頑張ってらっしゃい」\n");
        player_rest_hp = player_max_hp;
        player_rest_mp = player_max_mp;
        echof("お母さんの手料理でHPとMPが全回復した！\n");
        break;

    case 'I': // アイテムショップ
        echof("アイテムショップへ入った！\n");
        if (is_same_map_name(map_name, MAP_FIRST_TOWN))
            item_shop(1, 2, 3, 7, 8, -1);
        else if (is_same_map_name(map_name, MAP_SECOND_TOWN))
            item_shop(1, 2, 3, 4, 7, 8, 9, -1);
        else if (is_same_map_name(map_name, MAP_THIRD_TOWN))
            item_shop(2, 3, 4, 8, 9, 10, -1);
        else if (is_same_map_name(map_name, MAP_FOURTH_TOWN))
            item_shop(3, 4, 5, 9, 10, 11, -1);
        else if (is_same_map_name(map_name, MAP_FIFTH_TOWN))
            item_shop(4, 5, 6, 10, 11, 12, -1);
        break;

    case 'W': // 武器屋
        echof("武器屋へ入った！\n");
        if (is_same_map_name(map_name, MAP_FIRST_TOWN))
            weapon_shop(1, 2, 3, -1);
        else if (is_same_map_name(map_name, MAP_SECOND_TOWN))
            weapon_shop(2, 3, 4, 10, 11, 12, -1);
        else if (is_same_map_name(map_name, MAP_THIRD_TOWN))
            weapon_shop(4, 5, 6, 13, 14, 15, -1);
        else if (is_same_map_name(map_name, MAP_FOURTH_TOWN))
            weapon_shop(6, 7, 8, 13, 14, 15, 25, -1);
        else if (is_same_map_name(map_name, MAP_FIFTH_TOWN))
            weapon_shop(7, 8, 9, 16, 17, -1);
        break;

    case 'Y': // よろず屋
        echof("よろず屋へ入った！\n");
        if (is_same_map_name(map_name, MAP_FIRST_TOWN)) {
            all_shop(1, 2, 3, -1, 1, 2, 3, -1);
        }
        break;

    case 'M': // 魔導書屋 または 魔王城の転移魔法陣
        if (is_same_map_name(map_name, MAP_THIRD_TOWN)) {
            static const int ids[] = {8, 15, 2, 9, 16, 22};
            static const int prices[] = {50, 50, 100, 100, 100, 100};
            open_magic_shop("サードリィ魔導書屋", ids, prices, 6);
        } else if (is_same_map_name(map_name, MAP_FOURTH_TOWN)) {
            static const int ids[] = {3, 10, 17, 23, 45, 46, 26, 27};
            static const int prices[] = {250, 250, 250, 250, 150, 250, 200, 200};
            open_magic_shop("イーヨン魔導書屋", ids, prices, 8);
        } else if (is_same_map_name(map_name, MAP_FIFTH_TOWN)) {
            static const int ids[] = {4, 11, 18, 48, 24, 25, 28, 29, 33, 35};
            static const int prices[] = {500, 500, 500, 500, 600, 1200, 600, 600, 400, 800};
            open_magic_shop("フィファイナル大魔導書庫", ids, prices, 10);
        } else if (is_same_map_name(map_name, MAP_MAOU_CASTLE)) {
            if (!story_progress[SP_BOSS_MAOU]) {
                echof("不思議な文様が床に刻まれているが、今は反応しない…\n");
                echof("まずは魔王を倒さなければならないようだ。\n");
            } else {
                echof("魔王城の一角から、転移魔法と思われる文様が書かれた部屋が"
                      "見つかった。\n");
                echof("文様が強く輝き、%sを遠い空の彼方へと導く……！\n", name);
                request_map_transition(MAP_MOON, 0);
                return 0;
            }
        }
        break;

    case 'R': { // 宿屋・回復ポイント
        static const struct {
            const char* map;
            const char* spot;
        } inns[] = {{MAP_THIRD_TOWN, "サードリィの宿屋"},
                    {MAP_FOURTH_TOWN, "イーヨンの宿屋"},
                    {MAP_FIFTH_TOWN, "フィファイナルの宿屋"},
                    {MAP_MAOU_CASTLE, "癒やしの魔方陣"},
                    {MAP_DARK_MOON, "深淵の泉"}};
        size_t i;
        for (i = 0; i < sizeof(inns) / sizeof(inns[0]); i++) {
            if (is_same_map_name(map_name, inns[i].map)) {
                heal_and_save_spot(inns[i].spot, map_name);
                break;
            }
        }
        break;
    }

    case 'E': // 雷のダンジョン「戦艦デュートリオン」
        if (is_same_map_name(map_name, MAP_FIFTH_TOWN)) {
            echof("雷のダンジョン「戦艦デュートリオン」へ突入した！\n");
            request_map_transition(MAP_DUNGEON_THUNDER, 0);
            return 0;
        }
        break;

    case 'F': // 炎のダンジョン「地獄の門」
        if (is_same_map_name(map_name, MAP_FIFTH_TOWN)) {
            echof("炎のダンジョン「地獄の門」へ突入した！\n");
            request_map_transition(MAP_DUNGEON_FLAME, 0);
            return 0;
        }
        break;

    case 'G': // 氷のダンジョン「大氷河期」
        if (is_same_map_name(map_name, MAP_FIFTH_TOWN)) {
            echof("氷のダンジョン「大氷河期」へ突入した！\n");
            request_map_transition(MAP_DUNGEON_ICE, 0);
            return 0;
        }
        break;

    case 'S': // 聖剣の神殿
        if (is_same_map_name(map_name, MAP_FIFTH_TOWN)) {
            if (story_progress[SP_GOT_SACRED_SWORD]) {
                echof("聖剣の台座が静かに輝いている。\n");
            } else if (story_progress[SP_KEY_THUNDER] && story_progress[SP_KEY_FLAME] && story_progress[SP_KEY_ICE]) {
                echof("3つのカギが共鳴し、聖剣への道が開かれた！！\n");
                play_se("get_item.mp3");
                can_weapon[18] = 1;
                story_progress[SP_GOT_SACRED_SWORD] = 1;
                echof("勇者%sは【聖剣】を手に入れた！\n", name);
                echof("対「魔王」特効1."
                      "75倍の伝説の剣だ！さっそく装備しておこう。\n");
                change(18);
                echof("現在の攻撃力：%d\n", sum_ap);
            } else {
                echof("聖剣への扉は固く閉ざされている。\n");
                echof("それぞれのダンジョンが守っていた3つのカギが必要だ！\n");
                echof("・雷のカギ（戦艦デュートリオン）: %s\n", story_progress[SP_KEY_THUNDER] ? "入手済み" : "未入手");
                echof("・炎のカギ（地獄の門）          : %s\n", story_progress[SP_KEY_FLAME] ? "入手済み" : "未入手");
                echof("・氷のカギ（大氷河期）          : %s\n", story_progress[SP_KEY_ICE] ? "入手済み" : "未入手");
            }
        }
        break;

    case 'H': // フィールドの旅人
        if (is_same_map_name(map_name, MAP_SECOND_TO_THIRD_1)) {
            echof("旅人「セカンドラの東にはサードリィがあるぞ。」\n");
            echof("旅人「噂では、四天王の一人『火炎の大魔法使い』は氷属性に弱い"
                  "らしい！」\n");
        } else if (is_same_map_name(map_name, MAP_FIRST_TO_SECOND)) {
            echof("旅人「この先で四天王・氷結の槍騎士が待ち構えているぞ。炎魔法"
                  "が有効らしい。」\n");
        }
        break;

    case 'T': // 看板・宝箱・石碑
        if (is_same_map_name(map_name, MAP_FIRST_TO_SECOND)) {
            echof("【看板】この先 "
                  "セカンドラ。\n四天王の一人「氷結の槍騎士」が出没中！要注意！"
                  "\n");
        } else if (is_same_map_name(map_name, MAP_FOURTH_TO_FIFTH_3)) {
            echof("【看板】この先 "
                  "最後の街フィファイナル。\n四天王最後の一人「嵐の精霊」に注意"
                  "せよ！\n");
        } else if (is_same_map_name(map_name, MAP_DUNGEON_THUNDER)) {
            handle_treasure_chest(SP_TREASURE_DUET, 21, 11, 2,
                                  "兵器庫の宝箱を開けた！\n雷属性最強武器【迅雷】と【ハイパーポー"
                                  "ション】2個を手に入れた！\n");
        } else if (is_same_map_name(map_name, MAP_DUNGEON_FLAME)) {
            handle_treasure_chest(SP_TREASURE_HELL, 20, 5, 2,
                                  "業火の宝箱を開けた！\n炎属性最強武器【業火】"
                                  "と【傷薬・改】2個を手に入れた！\n");
        } else if (is_same_map_name(map_name, MAP_DUNGEON_ICE)) {
            handle_treasure_chest(SP_TREASURE_ICE, 19, 6, 2,
                                  "氷河の宝箱を開けた！\n氷属性最強武器【氷花】"
                                  "と【宝玉】2個を手に入れた！\n");
        } else if (is_same_map_name(map_name, MAP_MOON)) {
            if (!can_weapon[22]) {
                play_se("get_item.mp3");
                can_weapon[22] = 1;
                can_magics[36] = 1;
                echof("月の石碑から聖なる光があふれ出した！\n");
                echof("武器【楽園】（対魔王・死神特効2倍）と "
                      "聖魔法【ルミナス】を授かった！\n");
            }
            heal_and_save_spot("月の石碑", map_name);
        }
        break;

    case 'J':   // フィールドクエスト1 (quest.c / quest.json へ委譲)
    case 'K':   // フィールドクエスト2 (quest.c / quest.json へ委譲)
    case 'L': { // フィールドクエスト3 (quest.c / quest.json へ委譲)
        int qid = find_quest_id_for_event(map_name, symbol);
        if (qid > 0) {
            quest(qid);
        } else {
            echof("【%c】何も起こらなかった...\n", symbol);
        }
        break;
    }

    case 'Z':
    case 'z':
        if (is_same_map_name(map_name, MAP_SECOND_TO_THIRD_2)) {
            if (story_progress[SP_BOSS_FLAME_MAGE] == 0) {
                echof("辺りが炎の熱気に包まれた！四天王が一人、火炎の大魔法使い"
                      "が現れた！\n");
                echof("「あたしは四天王が一人、火炎の大魔法使いよ！」\n");
                echof("「あなたが氷結の槍騎士を倒した勇者ね」\n");
                echof("「あなたがどれだけ強いかわからないけれど」\n");
                echof("「私の炎で焼いてあげる！」\n");
                result = battle_boss(9);
                if (result == 1) {
                    story_progress[SP_BOSS_FLAME_MAGE] = 1;
                    echof("「あたしもやられるなんて...」\n");
                    echof("「魔王様...私じゃ止められないみたいだから」\n");
                    echof("「あとは2人に託すことにするよ」\n");
                    echof("じゃあね！\n");
                    echof("～火炎の大魔法使いはどこかに消えた～\n");
                } else {
                    echof("「あれ？　勇者の力ってこんなもんなの？」\n");
                    echof("「うーん..."
                          "もっと楽しみたかったけど、しかたないか」\n");
                    echof("「じゃあね勇者サマ」\n");
                    echof("ゲームオーバー\n");
                }
            }
        } else if (is_same_map_name(map_name, MAP_THIRD_TO_FOURTH_2)) {
            if (story_progress[SP_BOSS_THUNDER_CORD] == 0) {
                echof("激しい雷鳴とともに、四天王が一人、電撃のコードが現れた！"
                      "\n");
                echof("「俺は四天王が一人、電撃のコードだ！」\n");
                echof("「お前のせいで四天王もとうとう俺とあと一人だぜ」\n");
                echof("「ここが正念場だ、四天王の名に恥じない力を」\n");
                echof("「お前にぶつけてやる！！」\n");
                result = battle_boss(15);
                if (result == 1) {
                    story_progress[SP_BOSS_THUNDER_CORD] = 1;
                    echof("「結局俺もやられちまったな...」\n");
                    echof("「悔しいがあいつに頼るしかなくなっちまったな」\n");
                    echof("「あいつがお前を倒してくれることを願ってるぜ」\n");
                    echof("あばよ！\n");
                    echof("～電撃のコードはどこかに消えた～\n");
                } else {
                    echof("「ようやく倒れてくれたな」\n");
                    echof("「先に倒れた2人の仇だぜ」\n");
                    echof("「恨むんじゃねえぞ！」\n");
                    echof("ゲームオーバー\n");
                }
            }
        } else if (is_same_map_name(map_name, MAP_FOURTH_TO_FIFTH_3)) {
            if (story_progress[SP_BOSS_STORM_SPIRIT] == 0) {
                echof("激しい突風が吹き荒れる！四天王最後の1人、嵐の精霊が現れ"
                      "た！\n");
                echof("「私は四天王が一人、嵐の精霊です。」\n");
                echof("「あなたが勇者なのですね、やっとお会いできました。」\n");
                echof("「あなたがほかの3人を倒したのでとうとう私一人となりまし"
                      "た。」\n");
                echof("「魔王様の命令であなたをここで止めるように言われているの"
                      "で、」\n");
                echof("「出し惜しみなく、行かせていただきますね。」\n");
                echof("～四天王の一人　嵐の精霊が勝負を仕掛けてきた！～\n");
                result = battle_boss(33);
                if (result == 1) {
                    story_progress[SP_BOSS_STORM_SPIRIT] = 1;
                    echof("「あら、私もやられてしまうとは、さすが勇者ですね。」"
                          "\n");
                    echof("「これで四天王は全滅...ですが、」\n");
                    echof("「これで終わりではありません。」\n");
                    echof("「あなたが強くなっていくように、私たち魔王に仕える種"
                          "族も魔王様の力で強くなるのです」\n");
                    echof("この言葉を覚えておいてくださいね、では。」\n");
                    echof("～嵐の精霊はどこかに消えた～\n");
                } else {
                    echof("「ふふ…ここまでよく頑張りましたね。」\n");
                    echof("「ですが、魔王様の御前には進ませるわけにはまいりませ"
                          "ん。」\n");
                    echof("ゲームオーバー\n");
                }
            }
        } else if (is_same_map_name(map_name, MAP_DUNGEON_THUNDER)) {
            if (story_progress[SP_KEY_THUNDER] == 0) {
                echof("最深部で【最終防衛ユニット　閃光】が起動した！\n");
                result = battle_boss(18);
                if (result == 1) {
                    story_progress[SP_KEY_THUNDER] = 1;
                    play_se("get_item.mp3");
                    echof("最終防衛ユニット　閃光を撃破し、【雷のカギ】を手に入"
                          "れた！\n");
                }
            } else {
                echof("戦艦の守護者はすでに倒れている。\n");
            }
        } else if (is_same_map_name(map_name, MAP_DUNGEON_FLAME)) {
            if (story_progress[SP_KEY_FLAME] == 0) {
                echof("最深部で【地獄の堕天使】が立ち塞がった！\n");
                result = battle_boss(12);
                if (result == 1) {
                    story_progress[SP_KEY_FLAME] = 1;
                    play_se("get_item.mp3");
                    echof("地獄の堕天使を撃破し、【炎のカギ】を手に入れた！\n");
                }
            } else {
                echof("地獄の門の守護者はすでに倒れている。\n");
            }
        } else if (is_same_map_name(map_name, MAP_DUNGEON_ICE)) {
            if (story_progress[SP_KEY_ICE] == 0) {
                echof("最深部で【大氷河の魔王】が立ち塞がった！\n");
                result = battle_boss(6);
                if (result == 1) {
                    story_progress[SP_KEY_ICE] = 1;
                    play_se("get_item.mp3");
                    echof("大氷河の魔王を撃破し、【氷のカギ】を手に入れた！\n");
                }
            } else {
                echof("大氷河の守護者はすでに倒れている。\n");
            }
        } else if (is_same_map_name(map_name, MAP_MAOU_CASTLE)) {
            if (story_progress[SP_BOSS_TRIO_EVO] == 0) {
                echof("魔王の間へ続く通路で、進化した三銃士が立ち塞がった！！\n");
                echof("コード「よく来たな勇者」\n");
                echof("エレメンタル「あんたにやられてから、私たちは強くなったわ"
                      "！」\n");
                echof("剣士「ここが正念場、今ここで、貴様を仕留める！」\n");
                echof("進化した三銃士との3連戦が始まる！！\n");

                result = battle_boss(31);
                if (result != 1) {
                    echof("コード「ここまでだな、勇者！」\n");
                    break;
                }
                echof("エレメンタル「次はあたしが相手よ！」\n");
                result = battle_boss(30);
                if (result != 1) {
                    echof("エレメンタル「あんたの実力もここまでね！」\n");
                    break;
                }
                echof("剣士「最後はこの俺だ！全力で参る！」\n");
                result = battle_boss(29);
                if (result != 1) {
                    echof("最後の砦へは進ませない！\n");
                    break;
                }
                story_progress[SP_BOSS_TRIO_EVO] = 1;
                echof("進化した三銃士を見事に打ち破った！！\n");
                echof("ついに魔王の座への道が開かれた！\n");
            }
        } else if (is_same_map_name(map_name, MAP_MOON)) {
            if (story_progress[SP_BOSS_ANGEL] == 0) {
                echof("眩い光とともに、光を掲げる天使長が舞い降りた！\n");
                echof("「人の子よ、おやめなさい」\n");
                echof("「ここから先は人であるあなたが踏み込んではいけないのです"
                      "」\n");
                echof("「無理にでも、下界に帰っていただきますよ」\n");
                result = battle_boss(26);
                if (result == 1) {
                    story_progress[SP_BOSS_ANGEL] = 1;
                    echof("光を掲げる天使長を討伐した！\n");
                    echof("奥にある「黒き月（月中心部）」への道が開かれた！\n");
                }
            } else {
                echof("天使長はすでに討伐されている。\n");
            }
        } else if (is_same_map_name(map_name, MAP_DARK_MOON)) {
            if (story_progress[SP_BOSS_HANGED] == 0) {
                echof("（人の形をしたナニカがいる…）\n");
                echof("（！？）\n");
                echof("（その人物は自分に襲い掛かってきた！）\n");
                result = battle_boss(32);
                if (result == 1) {
                    story_progress[SP_BOSS_HANGED] = 1;
                    echof("刑死者を討伐した！\n");
                    echof("最深部から凄まじい死の気配が漂ってくる……。\n");
                }
            }
        }
        break;

    case 'D': // 魔王の座・死神の座
        if (is_same_map_name(map_name, MAP_MAOU_CASTLE)) {
            if (!story_progress[SP_BOSS_TRIO_EVO]) {
                echof("三銃士の気配が玉座を覆っている…まずは進化した三銃士(Z)"
                      "を倒そう！\n");
            } else if (story_progress[SP_BOSS_MAOU] == 0) {
                echof("魔王の座にたどり着いた。\n");
                echof("目の前には、数年前失踪したはずの父親がいた！\n");
                echof("「驚いたか？勇者よ」\n");
                echof("父親の中にいる何かがしゃべっている！！\n");
                echof("「私は数年前、お前の父親であるこの勇者にやられた」\n");
                echof("「だが！　慢心していたこの勇者の隙を見逃す私ではなかった"
                      "！」\n");
                echof("「私の魂はこの体に乗り移り」\n");
                echof("「再び魔王として復活したのだ！」\n");
                echof("「息子であるお前も勇者の素質を持っていたことは想定外だっ"
                      "た、」\n");
                echof("「しかし！　この体は以前のものよりよくなじむ！！」\n");
                echof("「体に刻まれた技術と魔力で、お前を打ち倒そうぞ！」\n");
                result = battle_boss(19);
                if (result == 1) {
                    story_progress[SP_BOSS_MAOU] = 1;
                    play_happy_ending();
                    if (!ask_yes_no("このまま第六章（魔王城の転移魔法陣の調査）"
                                    "を続けますか？ (y/n)：",
                                    'y')) {
                        game_finished = 1;
                        g_has_next_map = 0;
                        return 0;
                    }
                }
            } else {
                echof("魔王の座はすでに静まり返っている。\n");
            }
        } else if (is_same_map_name(map_name, MAP_DARK_MOON)) {
            if (!story_progress[SP_BOSS_HANGED]) {
                echof("（奥から恐ろしい気配がする…まずは立ち塞がる刑死者(Z)"
                      "を倒そう。）\n");
            } else if (story_progress[SP_BOSS_REAPER] == 0) {
                echof("月の中心部で、ついに【死神】と遭遇した！！\n");
                echof("死神との最後の戦いが始まる！\n");
                result = battle_boss(27);
                if (result == 1) {
                    story_progress[SP_BOSS_REAPER] = 1;
                    play_true_ending();
                    if (ask_yes_no("真エンドに到達しました！ゲームを終了します"
                                   "か？ (y:終了 / n:冒険を続ける)：",
                                   'y')) {
                        game_finished = 1;
                        g_has_next_map = 0;
                        return 0;
                    }
                }
            } else {
                echof("死神はすでに討伐され、この地には静寂が戻っている。\n");
            }
        }
        break;

    case 'N': // フィールドで次のエリア・町へ行くイベント
        if (is_same_map_name(map_name, MAP_FIRST_TO_SECOND)) {
            if (story_progress[SP_BOSS_ICE_KNIGHT] == 0) {
                echof("誰かが仁王立ちで立っている。\n");
                echof("誰かが話しかけてきた。\n");
                echof("「我は四天王が一人、氷結の槍騎士である」\n");
                echof("「魔王様に言われてきてみれば、なるほど、お前が新しい勇者"
                      "か」\n");
                echof("「魔王様はまた前のようになることを嫌がっていらっしゃる」"
                      "\n");
                cls();
                echof("「ここで引いてもらうぞ」\n");
                result = battle_boss(3);
                if (result == 1) {
                    story_progress[SP_BOSS_ICE_KNIGHT] = 1;
                    echof("「流石は前の勇者の息子か...」\n");
                    echof("「残念だが我ではかなわないようだ」\n");
                    echof("「残りの四天王に、この使命は託すとしよう」\n");
                    echof("「さらばだ」\n");
                    echof("～氷結の槍騎士はどこかに消えた～\n");
                    cls();
                    request_map_transition(MAP_SECOND_TOWN, 0);
                    return 0;
                } else {
                    echof("「勇者の息子というのは名前だけだったのだな」\n");
                    echof("「残念だが、ここは通すことができない。」\n");
                    echof("「また来世で会おう」\n");
                    echof("ゲームオーバー\n");
                    cls();
                    break;
                }
            } else {
                request_map_transition(MAP_SECOND_TOWN, 0);
                return 0;
            }
        } else if (is_same_map_name(map_name, MAP_SECOND_TO_THIRD_1)) {
            request_map_transition(
                story_progress[SP_BOSS_FLAME_MAGE] ? MAP_SECOND_TO_THIRD_2_AFTER : MAP_SECOND_TO_THIRD_2, 0);
            return 0;
        } else if (is_same_map_name(map_name, MAP_SECOND_TO_THIRD_2) ||
                   is_same_map_name(map_name, MAP_SECOND_TO_THIRD_2_AFTER)) {
            if (story_progress[SP_BOSS_FLAME_MAGE] == 0) {
                echof("火炎の結界が道を塞いでいる！まずは火炎の大魔法使いを倒そ"
                      "う。\n");
            } else {
                echof("サードリィへ到着した！\n");
                request_map_transition(MAP_THIRD_TOWN, 0);
                return 0;
            }
        } else if (is_same_map_name(map_name, MAP_THIRD_TO_FOURTH_1)) {
            request_map_transition(MAP_THIRD_TO_FOURTH_2, 0);
            return 0;
        } else if (is_same_map_name(map_name, MAP_THIRD_TO_FOURTH_2)) {
            if (story_progress[SP_BOSS_THUNDER_CORD] == 0) {
                echof("電撃の障壁が道を塞いでいる！まずは電撃のコードを倒そう。"
                      "\n");
            } else {
                echof("イーヨンへ到着した！\n");
                request_map_transition(MAP_FOURTH_TOWN, 0);
                return 0;
            }
        } else if (is_same_map_name(map_name, MAP_FOURTH_TO_FIFTH_1)) {
            request_map_transition(MAP_FOURTH_TO_FIFTH_2, 0);
            return 0;
        } else if (is_same_map_name(map_name, MAP_FOURTH_TO_FIFTH_2)) {
            request_map_transition(
                story_progress[SP_BOSS_STORM_SPIRIT] ? MAP_FOURTH_TO_FIFTH_3_AFTER : MAP_FOURTH_TO_FIFTH_3, 0);
            return 0;
        } else if (is_same_map_name(map_name, MAP_FOURTH_TO_FIFTH_3) ||
                   is_same_map_name(map_name, MAP_FOURTH_TO_FIFTH_3_AFTER)) {
            if (story_progress[SP_BOSS_STORM_SPIRIT] == 0) {
                echof("嵐の壁が立ち塞がっている！まずは嵐の精霊を倒そう。\n");
            } else {
                echof("最後の街・フィファイナルに到着した！\n");
                request_map_transition(MAP_FIFTH_TOWN, 0);
                return 0;
            }
        } else if (is_same_map_name(map_name, MAP_MOON)) {
            if (story_progress[SP_BOSS_ANGEL] == 0) {
                echof("強大な聖なる結界が道を塞いでいる！まずは天使長を倒そう。"
                      "\n");
            } else {
                echof("黒き月（月中心部）へ足を踏み入れた……。\n");
                request_map_transition(MAP_DARK_MOON, 0);
                return 0;
            }
        }
        break;

    case 'Q': // 町で外に出るイベント
        if (is_same_map_name(map_name, MAP_FIRST_TOWN)) {
            echof("サイショー村を出た！セカンドラを目指そう！\n");
            request_map_transition(MAP_FIRST_TO_SECOND, 0);
            return 0;
        } else if (is_same_map_name(map_name, MAP_SECOND_TOWN)) {
            echof("セカンドラを出た！次の街サードリィを目指そう！\n");
            request_map_transition(MAP_SECOND_TO_THIRD_1, 0);
            return 0;
        } else if (is_same_map_name(map_name, MAP_THIRD_TOWN)) {
            echof("サードリィを出た！次の街イーヨンを目指そう！\n");
            request_map_transition(MAP_THIRD_TO_FOURTH_1, 0);
            return 0;
        } else if (is_same_map_name(map_name, MAP_FOURTH_TOWN)) {
            echof("イーヨンを出発し、フィファイナルを目指した！\n");
            request_map_transition(MAP_FOURTH_TO_FIFTH_1, 0);
            return 0;
        } else if (is_same_map_name(map_name, MAP_FIFTH_TOWN)) {
            if (!story_progress[SP_GOT_SACRED_SWORD]) {
                echof("魔王の城へ乗り込むには【聖剣】が必要だ！\n");
                echof("3つのダンジョン（E/F/"
                      "G）を攻略し、聖剣の神殿（S）へ向かおう！\n");
            } else {
                echof("聖剣を携え、ついにラストダンジョン【魔王城】へ突入した！"
                      "！\n");
                request_map_transition(MAP_MAOU_CASTLE, 0);
                return 0;
            }
        }
        break;

    case 'V': { // 前の町・エリアに戻るイベント
        static const struct {
            const char* from_map;
            const char* to_map;
            const char* msg;
        } back_transitions[] = {{MAP_FIRST_TO_SECOND, MAP_FIRST_TOWN, "サイショームラへ戻った！\n"},
                                {MAP_SECOND_TOWN, MAP_FIRST_TO_SECOND, "セカンドラを出た！\n"},
                                {MAP_SECOND_TO_THIRD_1, MAP_SECOND_TOWN, "セカンドラへ戻った！\n"},
                                {MAP_SECOND_TO_THIRD_2, MAP_SECOND_TO_THIRD_1, NULL},
                                {MAP_SECOND_TO_THIRD_2_AFTER, MAP_SECOND_TO_THIRD_1, NULL},
                                {MAP_THIRD_TO_FOURTH_1, MAP_THIRD_TOWN, "サードリィへ戻った！\n"},
                                {MAP_THIRD_TO_FOURTH_2, MAP_THIRD_TO_FOURTH_1, NULL},
                                {MAP_FOURTH_TOWN, MAP_THIRD_TO_FOURTH_2, "イーヨンを出た！\n"},
                                {MAP_FOURTH_TO_FIFTH_1, MAP_FOURTH_TOWN, NULL},
                                {MAP_FOURTH_TO_FIFTH_2, MAP_FOURTH_TO_FIFTH_1, NULL},
                                {MAP_FOURTH_TO_FIFTH_3, MAP_FOURTH_TO_FIFTH_2, NULL},
                                {MAP_FOURTH_TO_FIFTH_3_AFTER, MAP_FOURTH_TO_FIFTH_2, NULL},
                                {MAP_DUNGEON_THUNDER, MAP_FIFTH_TOWN, "フィファイナルへ戻った！\n"},
                                {MAP_DUNGEON_FLAME, MAP_FIFTH_TOWN, "フィファイナルへ戻った！\n"},
                                {MAP_DUNGEON_ICE, MAP_FIFTH_TOWN, "フィファイナルへ戻った！\n"},
                                {MAP_MAOU_CASTLE, MAP_FIFTH_TOWN, "フィファイナルへ戻った！\n"},
                                {MAP_MOON, MAP_MAOU_CASTLE, "魔王城へ戻った！\n"},
                                {MAP_DARK_MOON, MAP_MOON, "月へ戻った！\n"}};
        size_t i;

        if (is_same_map_name(map_name, MAP_THIRD_TOWN)) {
            echof("サードリィを出た！\n");
            request_map_transition(
                story_progress[SP_BOSS_FLAME_MAGE] ? MAP_SECOND_TO_THIRD_2_AFTER : MAP_SECOND_TO_THIRD_2, 1);
            return 0;
        }
        if (is_same_map_name(map_name, MAP_FIFTH_TOWN)) {
            echof("フィファイナルを出た！\n");
            request_map_transition(
                story_progress[SP_BOSS_STORM_SPIRIT] ? MAP_FOURTH_TO_FIFTH_3_AFTER : MAP_FOURTH_TO_FIFTH_3, 1);
            return 0;
        }
        for (i = 0; i < sizeof(back_transitions) / sizeof(back_transitions[0]); i++) {
            if (is_same_map_name(map_name, back_transitions[i].from_map)) {
                if (back_transitions[i].msg)
                    echof("%s", back_transitions[i].msg);
                request_map_transition(back_transitions[i].to_map, 1);
                return 0;
            }
        }
        break;
    }

    default:
        echof("【%c】何も起こらなかった...\n", symbol);
        break;
    }
    cls();
    return 1;
}

/* 引数: map = 現在のマップ、key = 入力キー、has_enemy =
 * 敵の有無、enemy_ids/enemy_count = 敵一覧 */
int move_player(Map* map, char key, int has_enemy, const int enemy_ids[], int enemy_count, double encounter_rate) {
    int next_x = map->player_x, next_y = map->player_y;

    switch (key) {
    case 'w':
    case 'W':
        next_y--;
        break;
    case 's':
    case 'S':
        next_y++;
        break;
    case 'a':
    case 'A':
        next_x--;
        break;
    case 'd':
    case 'D':
        next_x++;
        break;
    case 'q':
    case 'Q':
        use_map_item();
        return 1;
    case 'e':
    case 'E':
        set_cursor_visible(1);
        change(0);
        return 1;
    case 'p':
    case 'P':
        show_status_and_save(map->current_map_name);
        return 1;
    default:
        return 1;
    }

    if (next_x < 0 || next_x >= map->width || next_y < 0 || next_y >= map->height)
        return 1;
    if (map->grid[next_y][next_x] == TILE_WALL)
        return 1;

    map->player_x = next_x;
    map->player_y = next_y;
    g_active_map_x = next_x;
    g_active_map_y = next_y;

    if (map->grid[next_y][next_x] == TILE_EVENT) {
        clear_pending_map_input();
        if (!handle_event_point(map->event_id[next_y][next_x], map->current_map_name))
            return 0;
        if (game_finished)
            return 0;
    }

    if (has_enemy && enemy_count > 0 && rand() % 100 < encounter_rate * 100.0) {
        clear_pending_map_input();
        set_cursor_visible(1);
        cls();
        echof("モンスターが現れた！\n");
        play_bgm("battle.mp3");
        battle(enemy_ids[rand() % enemy_count]);
        play_bgm("set_up.mp3");
        cls();
    }
    return 1;
}

static void start_map_mode_single(const char* filename, int spawn_id, int has_enemy, va_list args) {
    Map map;
    char key, event_symbols[32];
    const char* event_descs[32];
    int enemy_ids[64], enemy_count = 0, event_count = 0, eid;
    double encounter_rate = 0.05;

    if (has_enemy) {
        while ((eid = va_arg(args, int)) != -1) {
            enemy_ids[enemy_count++] = eid;
            if (enemy_count >= 64)
                break;
        }
        encounter_rate = va_arg(args, double);
    }

    cls();
    if (strcmp(filename, "random") == 0) {
        while (event_count < 32) {
            int sym = va_arg(args, int);
            if (sym == -1)
                break;
            event_symbols[event_count] = (char)sym;
            event_descs[event_count] = va_arg(args, char*);
            event_count++;
        }
        generate_random_map(&map, event_symbols, event_count, event_descs);
    } else {
        if (!load_map_from_file(&map, filename, spawn_id)) {
            g_resume_position_pending = 0;
            getchar();
            return;
        }
    }

    apply_resume_position(&map);
    g_active_map_x = map.player_x;
    g_active_map_y = map.player_y;

    is_currently_in_map = 1;
    strncpy(current_active_map, map.current_map_name, sizeof(current_active_map) - 1);
    current_active_map[sizeof(current_active_map) - 1] = '\0';
    auto_save(1, current_active_map);

    while (1) {
        set_cursor_visible(0);
        display_map(&map);
        key = (char)read_map_key();
        if (!move_player(&map, key, has_enemy, enemy_ids, enemy_count, encounter_rate))
            break;
    }

    is_currently_in_map = 0;
    set_cursor_visible(1);
    free_map(&map);
    cls();
}

static void run_map_with_config(const char* map_name, int spawn_id) {
    if (is_same_map_name(map_name, MAP_FIRST_TO_SECOND)) {
        start_map_mode(MAP_FIRST_TO_SECOND, spawn_id, 1, 1, 7, 13, -1, 0.10);
    } else if (is_same_map_name(map_name, MAP_SECOND_TO_THIRD_1) || is_same_map_name(map_name, MAP_SECOND_TO_THIRD_2) ||
               is_same_map_name(map_name, MAP_SECOND_TO_THIRD_2_AFTER)) {
        start_map_mode(map_name, spawn_id, 1, 13, 7, 1, 2, 8, 14, -1, 0.08);
    } else if (is_same_map_name(map_name, MAP_THIRD_TO_FOURTH_1)) {
        start_map_mode(MAP_THIRD_TO_FOURTH_1, spawn_id, 1, 2, 8, 14, 4, 10, 16, -1, 0.05);
    } else if (is_same_map_name(map_name, MAP_THIRD_TO_FOURTH_2)) {
        start_map_mode(MAP_THIRD_TO_FOURTH_2, spawn_id, 1, 2, 8, 14, 4, 10, 16, -1, 0.08);
    } else if (is_same_map_name(map_name, MAP_FOURTH_TO_FIFTH_1) || is_same_map_name(map_name, MAP_FOURTH_TO_FIFTH_2) ||
               is_same_map_name(map_name, MAP_FOURTH_TO_FIFTH_3) ||
               is_same_map_name(map_name, MAP_FOURTH_TO_FIFTH_3_AFTER) || is_same_map_name(map_name, MAP_MAOU_CASTLE)) {
        start_map_mode(map_name, spawn_id, 1, 4, 10, 16, 28, -1, 0.08);
    } else if (is_same_map_name(map_name, MAP_DUNGEON_THUNDER)) {
        start_map_mode(MAP_DUNGEON_THUNDER, spawn_id, 1, 14, 16, 17, -1, 0.10);
    } else if (is_same_map_name(map_name, MAP_DUNGEON_FLAME)) {
        start_map_mode(MAP_DUNGEON_FLAME, spawn_id, 1, 8, 10, 11, -1, 0.10);
    } else if (is_same_map_name(map_name, MAP_DUNGEON_ICE)) {
        start_map_mode(MAP_DUNGEON_ICE, spawn_id, 1, 2, 4, 5, -1, 0.10);
    } else if (is_same_map_name(map_name, MAP_MOON)) {
        start_map_mode(MAP_MOON, spawn_id, 1, 21, 22, 23, 24, -1, 0.09);
    } else if (is_same_map_name(map_name, MAP_DARK_MOON)) {
        start_map_mode(MAP_DARK_MOON, spawn_id, 1, 23, 24, 25, 28, -1, 0.09);
    } else {
        start_map_mode(map_name, spawn_id, 0);
    }
}

static void process_pending_map_transitions(void) {
    while (g_has_next_map && !game_finished) {
        char target[256];
        int target_spawn = g_next_spawn_id;
        strncpy(target, g_next_map_name, sizeof(target) - 1);
        target[sizeof(target) - 1] = '\0';
        g_has_next_map = 0;
        run_map_with_config(target, target_spawn);
    }
}

void enter_map_by_name(const char* map_name, int spawn_id) {
    int prev_inside = g_inside_enter_map;
    g_inside_enter_map = 1;
    request_map_transition(map_name, spawn_id);
    process_pending_map_transitions();
    g_inside_enter_map = prev_inside;
}

/* 引数: ファイル名、出現位置ID、敵の有無、敵IDの順に指定し、敵IDは-1で終了 */
void start_map_mode(const char* filename, int spawn_id, int has_enemy, ...) {
    va_list args;
    va_start(args, has_enemy);
    start_map_mode_single(filename, spawn_id, has_enemy, args);
    va_end(args);
    if (!g_inside_enter_map && g_has_next_map && !game_finished) {
        g_inside_enter_map = 1;
        process_pending_map_transitions();
        g_inside_enter_map = 0;
    }
}
