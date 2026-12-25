// 重複してインクルードされるのを防ぐためのヘッダガード
#ifndef SEMICOLON_LAB_HEADER_H
#define SEMICOLON_LAB_HEADER_H

#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifndef va_copy
  #ifdef __va_copy
    #define va_copy(dest, src) __va_copy(dest, src)
  #elif defined(_va_copy)
    #define va_copy(dest, src) _va_copy(dest, src)
  #else
    #define va_copy(dest, src) ((dest) = (src))
  #endif
#endif

#if defined(__unix__) || defined(__APPLE__)
#include <iconv.h>
#endif

#ifdef _WIN32
#include <conio.h>
#include <windows.h>
#include <mmsystem.h>

#elif defined(__unix__) || defined(__APPLE__) || defined(__linux__)
#include <termios.h>
#include <unistd.h>
#define Sleep(ms) usleep((ms) * 1000)
#else
#error "Unsupported platform"
#endif

#if defined(_WIN32) && defined(_MSC_VER)
// MSVCでビルドする場合はWindowsのマルチメディアライブラリをリンクする。
#pragma comment(lib, "winmm.lib")
#endif

#define MAP_FIRST_TOWN "map/サイショームラ.txt"
#define MAP_SECOND_TOWN "map/セカンドラ.txt"
#define MAP_THIRD_TOWN "map/サードリィ.txt"
#define MAP_FOURTH_TOWN "map/イーヨン.txt"
#define MAP_FIFTH_TOWN "map/フィファイナル.txt"
#define MAP_FIRST_TO_SECOND "map/サイショームラからセカンドラ.txt"
#define MAP_SECOND_TO_THIRD_1 "map/セカンドラからサードリィ(1 in 2).txt"
#define MAP_SECOND_TO_THIRD_2 "map/セカンドラからサードリィ(2 in 2).txt"
#define MAP_SECOND_TO_THIRD_2_AFTER "map/セカンドラからサードリィ(2 in 2) ボス討伐後.txt"
#define MAP_THIRD_TO_FOURTH_1 "map/サードリィからイーヨン(1 in 2) .txt"
#define MAP_THIRD_TO_FOURTH_2 "map/サードリィからイーヨン(2 in 2) .txt"
#define MAP_FOURTH_TO_FIFTH_1 "map/イーヨンからフィファイナル(1 in 3).txt"
#define MAP_FOURTH_TO_FIFTH_2 "map/イーヨンからフィファイナル(2 in 3).txt"
#define MAP_FOURTH_TO_FIFTH_3 "map/イーヨンからフィファイナル(3 in 3).txt"
#define MAP_FOURTH_TO_FIFTH_3_AFTER "map/イーヨンからフィファイナル(3 in 3)ボス討伐後.txt"
#define MAP_DUNGEON_THUNDER "map/戦艦デュートリオン.txt"
#define MAP_DUNGEON_FLAME "map/地獄の門.txt"
#define MAP_DUNGEON_ICE "map/大氷河期.txt"
#define MAP_MAOU_CASTLE "map/魔王城.txt"
#define MAP_MOON "map/月.txt"
#define MAP_DARK_MOON "map/黒き月.txt"

/* story_progress インデックス定義 */
#define SP_BOSS_ICE_KNIGHT 0
#define SP_BOSS_FLAME_MAGE 1
#define SP_BOSS_THUNDER_CORD 2
#define SP_BOSS_STORM_SPIRIT 3
#define SP_KEY_THUNDER 4
#define SP_KEY_FLAME 5
#define SP_KEY_ICE 6
#define SP_GOT_SACRED_SWORD 7
#define SP_BOSS_TRIO_EVO 8
#define SP_BOSS_MAOU 9
#define SP_BOSS_ANGEL 10
#define SP_BOSS_HANGED 11
#define SP_BOSS_REAPER 12
#define SP_QUEST_1_TO_2_J 13
#define SP_QUEST_1_TO_2_K 14
#define SP_QUEST_1_TO_2_L 15
#define SP_QUEST_2_TO_3_J 16
#define SP_QUEST_2_TO_3_K 17
#define SP_QUEST_2_TO_3_L 18
#define SP_QUEST_4_TO_5_J 19
#define SP_TREASURE_DUET 20
#define SP_TREASURE_HELL 21
#define SP_TREASURE_ICE 22

/* 引数: path = ファイルパス、mode = fopenのモード
 * WindowsではCP932、Linux/macOSではUTF-8でファイルを開く。
 */
static void log_error(const char* category, const char* format, ...) {
    FILE* fp;
    time_t now;
    struct tm* local_time;
    char timestamp[32];
    va_list args;

    fp = fopen("error.log", "a");
    if (fp == NULL)
        return;

    now = time(NULL);
    local_time = localtime(&now);
    if (local_time != NULL)
        strftime(timestamp, sizeof(timestamp), "%Y-%m-%d %H:%M:%S", local_time);
    else
        strcpy(timestamp, "unknown-time");

    fprintf(fp, "[%s] [%s] ", timestamp, category != NULL ? category : "GENERAL");
    va_start(args, format);
    vfprintf(fp, format, args);
    va_end(args);
    fputc('\n', fp);
    fclose(fp);
}

static void report_file_open_error(const char* path);

static FILE* project_fopen(const char* path, const char* mode) {
    char resolved_path[4096];
    FILE* fp;
    const char* open_path = path;
    size_t path_len = strlen(path);

    if (path_len >= 4 && strcmp(path + path_len - 4, ".csv") == 0 && strncmp(path, "csv/", 4) != 0 &&
        strncmp(path, "csv\\", 4) != 0) {
        snprintf(resolved_path, sizeof(resolved_path), "csv/%s", path);
        open_path = resolved_path;
    } else if (path_len >= 4 && strcmp(path + path_len - 4, ".mp3") == 0 && strncmp(path, "audio/", 6) != 0 &&
               strncmp(path, "audio\\", 6) != 0) {
        snprintf(resolved_path, sizeof(resolved_path), "audio/%s", path);
        open_path = resolved_path;
    } else if (path_len >= 4 && strcmp(path + path_len - 4, ".txt") == 0) {
        if (strncmp(path, "map_data/", 9) == 0) {
            snprintf(resolved_path, sizeof(resolved_path), "map/%s", path + 9);
            open_path = resolved_path;
        } else if (strncmp(path, "map_data\\", 9) == 0) {
            snprintf(resolved_path, sizeof(resolved_path), "map/%s", path + 9);
            open_path = resolved_path;
        } else if (strncmp(path, "map/", 4) != 0 && strncmp(path, "map\\", 4) != 0) {
            snprintf(resolved_path, sizeof(resolved_path), "map/%s", path);
            open_path = resolved_path;
        }
    }

#if defined(__unix__) || defined(__APPLE__)
    iconv_t converter = iconv_open("UTF-8", "CP932");
    char utf8_path[4096];
    char* input = (char*)open_path;
    char* output = utf8_path;
    size_t input_left = strlen(open_path);
    size_t output_left = sizeof(utf8_path) - 1;

    if (converter == (iconv_t)-1) {
        log_error("FILE", "iconv_open failed");
        perror("iconv_open");
        return NULL;
    }

    if (iconv(converter, &input, &input_left, &output, &output_left) == (size_t)-1) {
        int saved_errno = errno;
        iconv_close(converter);
        errno = saved_errno;
        log_error("FILE", "CP932 path conversion failed: %s", strerror(errno));
        perror("CP932 path conversion");
        return NULL;
    }

    *output = '\0';
    iconv_close(converter);
    FILE* fp = fopen(utf8_path, mode);
    if (fp == NULL && open_path != path) {
        fp = fopen(path, mode);
    }
    if (fp == NULL)
        report_file_open_error(open_path);
    return fp;
#else
    fp = fopen(open_path, mode);
    if (fp == NULL && open_path != path) {
        fp = fopen(path, mode);
    }
    if (fp == NULL)
        report_file_open_error(open_path);
    return fp;
#endif
}

/* Windowsではfopenをproject_fopenに置き換える */
#define fopen project_fopen

static void report_file_open_error(const char* path) {
    static char last_path[4096];
    if (strcmp(last_path, path) == 0)
        return;
    strncpy(last_path, path, sizeof(last_path) - 1);
    last_path[sizeof(last_path) - 1] = '\0';
    fprintf(stderr, "[FILE ERROR] cannot open %s: %s\n", path, strerror(errno));
    log_error("FILE", "cannot open %s: %s", path, strerror(errno));
}

static void report_csv_error(const char* path, const char* detail) {
    static char reported[32][256];
    static int reported_count = 0;
    char message[256];
    int i;

    snprintf(message, sizeof(message), "%s: %s", path, detail);
    for (i = 0; i < reported_count; i++) {
        if (strcmp(reported[i], message) == 0)
            return;
    }
    if (reported_count < 32) {
        strncpy(reported[reported_count], message, sizeof(reported[reported_count]) - 1);
        reported[reported_count][sizeof(reported[reported_count]) - 1] = '\0';
        reported_count++;
    }
    fprintf(stderr, "[CSV ERROR] %s\n", message);
    log_error("CSV", "%s", message);
}

static FILE* open_csv_file(const char* path) {
    FILE* fp = project_fopen(path, "r");
    int first_char;
    if (fp == NULL)
        return NULL;
    first_char = fgetc(fp);
    if (first_char == EOF) {
        report_csv_error(path, "file is empty or unreadable");
        fclose(fp);
        return NULL;
    }
    ungetc(first_char, fp);
    return fp;
}

static int read_csv_header(FILE* fp, const char* path, char* line, size_t line_size) {
    if (fgets(line, (int)line_size, fp) == NULL) {
        report_csv_error(path, "header is missing or unreadable");
        fclose(fp);
        return 0;
    }
    return 1;
}

static void report_csv_read_error(FILE* fp, const char* path) {
    if (ferror(fp))
        report_csv_error(path, "read error");
}

/* コンソールの文字コードを設定する。
   WindowsではCP932、Linux/macOSではUTF-8を使用する。 */
static void configure_console_encoding(void) {
#ifdef _WIN32
    SetConsoleCP(932);
    SetConsoleOutputCP(932);
#endif
}

/* 変数宣言 */
extern char user_select;      // ユーザーの選択。
extern char name[10000];      // プレイヤーの名前。
extern char call_name[10000]; // プレイヤーの呼び名。
extern int level_of_story;    // 選択したストーリーの難易度。
extern int money;             // プレイヤーの所持金。
extern int random_number;     // 汎用乱数。
extern int random_number2;    // 予備の乱数。
extern int cache;             // 汎用整数キャッシュ。
extern int cache2;            // 予備の整数キャッシュ。
extern int cache3[10000];     // 整数キャッシュ配列。
extern char cache_str[];      // 汎用文字列キャッシュ。
extern int result;            // 汎用の結果格納用変数。
extern int ap;                // アクションポイント。
extern int sum_ap;            // アクションポイントの合計。
extern int m_ap;              // 現在の最大アクションポイント。
extern int m_sum_ap;          // 最大アクションポイントの合計。
extern int current_weapon_id; // 現在装備している武器のID。
extern int can_magics[];      // 習得済み魔法のフラグ。
extern int can_weapon[];      // 使用可能な武器のフラグ。
extern int can_item[];        // 使用可能なアイテムのフラグ。
extern int player_max_hp;     // プレイヤーの最大HP。
extern int player_rest_hp;    // プレイヤーの残りHP。
extern int player_max_mp;
extern int player_rest_mp; // プレイヤーの残りMP。
extern int story_progress[];
extern int quest_status[];
extern int quest_kill_count[];
extern int player_level;
extern int player_exp;
extern int automatic_test_mode;
extern char current_active_map[128];
extern int is_currently_in_map;
extern int battle_no_escape;
extern int last_battle_escaped;
extern int game_finished;
int seek_level(void);

/* 関数宣言 */

/* 書式付きの文字列を表示する。
 引数: format = printf形式の書式文字列、後続の引数 = 書式指定に入れる値 */
void echof(const char* format, ...);
void echof_skip(const char* format, ...);
void register_named_voice(const char* name, const char* model_name, const char* style_name);
void register_named_voice_ex(const char* name,
                             const char* model_name,
                             const char* style_name,
                             double speed_scale,
                             double pitch_scale,
                             double intonation_scale,
                             double volume_scale);
void init_story_voices(void);
void echof_voice(const char* voice_name, const char* format, ...);
void echof_voice_parts(const char* voice_name, int part_count, ...);
void wait_for_input_line(void);
/* BGMを再生する。
 引数: ファイル名 */
void play_bgm(const char* filename);
/* BGMを停止する。
 引数: なし */
void stop_bgm(void);
/* SEを一度だけ再生する。BGMや他のSEと重ねて再生可能 */
void play_se(const char* filename);
/* 再生中のSEをすべて停止する */
void stop_se_all(void);
// 端末の表示を消去する。
void cls(void);
// 指定した敵との戦闘を実行する。
int battle(int e_id);
/* アイテムショップを開く。
 引数: first_id以降にアイテムIDを指定し、最後は-1で終了 */
int item_shop(int first_id, ...);
/* 武器ショップを開く。
 引数: first_id以降に武器IDを指定し、最後は-1で終了 */
int weapon_shop(int first_id, ...);
/* 総合ショップを開く。
 引数: 先にアイテムID、次に武器IDを指定し、それぞれ-1で終了 */
int all_shop(int first_id, ...);
/*
 * start_map_mode() の引数:
 *   filename  = マップファイル名。"random" の場合はランダムマップを生成する。
 *   spawn_id  = 通常マップで使用するプレイヤーの開始位置ID。
 *   has_enemy = 敵の有無。0 は敵なし、1 は敵あり。
 *
 * 通常マップの場合:
 *   start_map_mode("マップファイル名", spawn_id, 0);
 *   start_map_mode("マップファイル名", spawn_id, 1, 敵ID, 敵ID, ..., -1);
 *
 * "random" の場合:
 *   敵あり:
 *     start_map_mode("random", 0, 1,
 *                    敵ID, 敵ID, ..., -1,
 *                    イベント記号, イベント説明文,
 *                    イベント記号, イベント説明文, ..., -1);
 *   敵なし:
 *     start_map_mode("random", 0, 0,
 *                    イベント記号, イベント説明文,
 *                    イベント記号, イベント説明文, ..., -1);
 *
 * 敵IDの一覧は -1 で終了する。イベントは「記号」と「説明文」を
 * 必ずペアで指定し、最後に -1 を指定して終了する。
 * 例: start_map_mode("random", 0, 1, 20, 21, 22, -1,
 *                    'I', "アイテムショップ", 'B', "バトル", -1);
 */
void start_map_mode(const char* filename, int spawn_id, int has_enemy, ...);
// プレイヤーの装備を変更する。
void change(int weapon_id);
// ゲームデータを初期化する。
void set_up(void);
// プロローグを実行する。
void prologue(void);
// メインストーリーを実行する。
int story_1(void);
// デバッグメニューを実行する。
int debug(void);

void play_happy_ending(void);
void play_true_ending(void);
void enter_map_by_name(const char* map_name, int spawn_id);
void set_map_resume_position(const char* map_name, int x, int y);
int get_current_map_position(int* out_x, int* out_y);
void get_map_display_name(const char* map_path, char* name, size_t name_size);
int battle_boss(int e_id);
int save(int is_open_map, char map_name[]);
int auto_save(int is_open_map, const char* map_name);
int load(void);
int load_with_map(char* out_map_name, size_t map_name_size, int* out_is_open_map, int* out_map_x, int* out_map_y);
void fputs_string(char str[], FILE* fp);

// クエストを実行する。
int quest(int quest_id);
void check_quest_kill(int enemy_id);

typedef struct {
    int id;
    char name[64];
    int hp;
    int mp;
    int element_id;
    int skill_ids[4];
    float skill_probs[4];
    int atk;
    int exp;
    int gold;
} EnemyData;

int load_enemy_exp(int target_id);
int load_enemy_info(int target_id, EnemyData* out_enemy);
void set_cursor_visible(int visible);
const char* v_int(int val);
const char* v_float(double val);

#endif /* SEMICOLON_LAB_HEADER_H */
