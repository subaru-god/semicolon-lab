char user_select;

char name[10000];

char call_name[10000];

int level_of_story;

int money;

int random_number;

int random_number2;

int cache;

int cache2;

int cache3[10000];

char cache_str[10000];

int result;

int ap;

int sum_ap;

int m_ap;

int m_sum_ap;

int current_weapon_id = 0;

int can_magics[1000];

int can_weapon[1000];

int can_item[1000];

int player_max_hp = 100;

int player_rest_hp = 100;

int player_max_mp = 50;

int player_rest_mp = 50;

int story_progress[100];

int quest_status[100];

int quest_kill_count[100];

int player_level = 1;

int player_exp = 0;

int automatic_test_mode = 0;
char current_active_map[128] = "";
int is_currently_in_map = 0;

int battle_no_escape = 0;

int last_battle_escaped = 0;

int game_finished = 0;

#include "header.h"

static void clear_test_log(void)

{

    FILE *fp = fopen("test.log", "w");

    time_t now;

    struct tm *local_time;

    if (fp == NULL)
        return;

    now = time(NULL);

    local_time = localtime(&now);

    fprintf(fp, "Automatic test log\n");

    if (local_time != NULL) {

        fprintf(fp, "Timestamp: %04d-%02d-%02d %02d:%02d:%02d\n",

                local_time->tm_year + 1900, local_time->tm_mon + 1,

                local_time->tm_mday, local_time->tm_hour,

                local_time->tm_min, local_time->tm_sec);
    }

    fprintf(fp, "--------------------\n");

    fclose(fp);
}

static void write_test_log(const char *format, ...)

{

    FILE *fp = fopen("test.log", "a");

    va_list args;

    if (fp == NULL)
        return;

    va_start(args, format);

    vfprintf(fp, format, args);

    va_end(args);

    fputc('\n', fp);

    fclose(fp);
}

static int test_battle(int enemy_id)

{

    EnemyData enemy;

    if (enemy_id < 1)
        enemy_id = 20;

    printf("[INFO] battle: checking enemy ID %d in the enemy CSV\n", enemy_id);

    write_test_log("[INFO] battle: checking enemy ID %d", enemy_id);

    if (!load_enemy_info(enemy_id, &enemy)) {

        printf("[FAIL] battle: enemy ID %d was not found\n", enemy_id);

        write_test_log("[FAIL] battle: enemy ID %d was not found", enemy_id);

        return 1;
    }

    enemy.exp = load_enemy_exp(enemy_id);

    if (enemy.hp <= 0 || enemy.exp < 0) {

        printf("[FAIL] battle: enemy ID %d has invalid data (HP=%d, EXP=%d)\n",

               enemy_id, enemy.hp, enemy.exp);

        write_test_log(
            "[FAIL] battle: enemy ID %d has invalid data (HP=%d, EXP=%d)",

            enemy_id, enemy.hp, enemy.exp);

        return 1;
    }

    printf("[PASS] battle: enemy ID %d, name=%s, HP=%d, MP=%d, EXP=%d, "
           "element=%d\n",

           enemy_id, enemy.name, enemy.hp, enemy.mp, enemy.exp,
           enemy.element_id);

    write_test_log(
        "[PASS] battle: enemy ID %d, HP=%d, MP=%d, EXP=%d, element=%d",

        enemy_id, enemy.hp, enemy.mp, enemy.exp, enemy.element_id);

    return 0;
}

static int test_level(void)

{

    int old_level = player_level;

    int old_exp = player_exp;

    int old_max_hp = player_max_hp;

    int old_rest_hp = player_rest_hp;

    int old_max_mp = player_max_mp;

    int old_rest_mp = player_rest_mp;

    int old_ap = ap;

    int old_sum_ap = sum_ap;

    printf("[INFO] level: initial level=%d, EXP=%d, test EXP=100\n", old_level,
           old_exp);

    write_test_log("[INFO] level: initial level=%d, EXP=%d, test EXP=100",
                   old_level, old_exp);

    player_level = 1;

    player_exp = 100;

    seek_level();

    if (player_level < 2) {

        printf("[FAIL] level: EXP 100 did not trigger a level-up (level=%d)\n",
               player_level);

        write_test_log(
            "[FAIL] level: EXP 100 did not trigger a level-up (level=%d)",
            player_level);

        player_level = old_level;

        player_exp = old_exp;

        player_max_hp = old_max_hp;

        player_rest_hp = old_rest_hp;

        player_max_mp = old_max_mp;

        player_rest_mp = old_rest_mp;

        ap = old_ap;

        sum_ap = old_sum_ap;

        return 1;
    }

    printf(
        "[PASS] level: EXP 100 resulted in level %d, attack=%d, HP=%d, MP=%d\n",

        player_level, sum_ap, player_rest_hp, player_rest_mp);

    write_test_log(
        "[PASS] level: EXP 100 resulted in level %d, attack=%d, HP=%d, MP=%d",

        player_level, sum_ap, player_rest_hp, player_rest_mp);

    player_level = old_level;

    player_exp = old_exp;

    player_max_hp = old_max_hp;

    player_rest_hp = old_rest_hp;

    player_max_mp = old_max_mp;

    player_rest_mp = old_rest_mp;

    ap = old_ap;

    sum_ap = old_sum_ap;

    return 0;
}

static int test_csv(void)

{

    static const char *csv_names[] = {

        "敵.csv",   "属性対応.csv", "アイテム.csv", "武器.csv",
        "防具.csv", "技一覧.csv"

    };

    static const char *csv_log_names[] = {

        "enemy", "element", "item", "weapon",
        "armor", "skill"

    };

    int i;

    int failures = 0;

    for (i = 0; i < 6; i++) {

        FILE *fp = open_csv_file(csv_names[i]);

        char line[512];

        int data_rows = 0;

        printf("[INFO] csv: checking %s\n", csv_names[i]);

        write_test_log("[INFO] csv: checking %s", csv_log_names[i]);

        if (fp == NULL) {

            printf("[FAIL] csv: %s could not be opened\n", csv_names[i]);

            write_test_log("[FAIL] csv: %s could not be opened",
                           csv_log_names[i]);

            failures++;

            continue;
        }

        if (!read_csv_header(fp, csv_names[i], line, sizeof(line))) {

            printf("[FAIL] csv: %s has no header\n", csv_names[i]);

            write_test_log("[FAIL] csv: %s has no header", csv_log_names[i]);

            failures++;

            continue;
        }

        while (fgets(line, sizeof(line), fp) != NULL) {

            if (line[0] != '\r' && line[0] != '\n' && line[0] != '\0')
                data_rows++;
        }

        fclose(fp);

        if (data_rows == 0) {

            if (strcmp(csv_names[i], "防具.csv") == 0) {

                printf("[SKIP] csv: %s is a placeholder with no data rows\n",
                       csv_names[i]);

                write_test_log(
                    "[SKIP] csv: armor is a placeholder with no data rows");

            }

            else {

                printf("[FAIL] csv: %s has no data rows\n", csv_names[i]);

                write_test_log("[FAIL] csv: %s has no data rows",
                               csv_log_names[i]);

                failures++;
            }

        }

        else {

            printf("[PASS] csv: %s, header valid, data rows=%d\n", csv_names[i],
                   data_rows);

            write_test_log("[PASS] csv: %s, header valid, data rows=%d",
                           csv_log_names[i], data_rows);
        }
    }

    return failures;
}

static int test_mp3(void)

{

    static const char *mp3_names[] = {"audio/battle.mp3", "audio/get_item.mp3",
                                      "audio/set_up.mp3"};

    int i;

    int failures = 0;

    for (i = 0; i < 3; i++) {

        FILE *fp = fopen(mp3_names[i], "rb");

        printf("[INFO] mp3: checking %s\n", mp3_names[i]);

        write_test_log("[INFO] mp3: checking %s", mp3_names[i]);

        if (fp == NULL) {

            printf("[FAIL] mp3: %s could not be opened\n", mp3_names[i]);

            write_test_log("[FAIL] mp3: %s could not be opened", mp3_names[i]);

            failures++;

        }

        else {

            fgetc(fp);

            if (ferror(fp)) {

                printf("[FAIL] mp3: %s could not be read\n", mp3_names[i]);

                write_test_log("[FAIL] mp3: %s could not be read",
                               mp3_names[i]);

                failures++;

            }

            else {

                long file_size;

                fseek(fp, 0, SEEK_END);

                file_size = ftell(fp);

                printf(
                    "[PASS] mp3: %s exists and is readable, size=%ld bytes\n",

                    mp3_names[i], file_size);

                write_test_log(
                    "[PASS] mp3: %s exists and is readable, size=%ld bytes",

                    mp3_names[i], file_size);
            }

            fclose(fp);
        }
    }

    return failures;
}

static int test_map(void)

{

    static const char *map_names[] = {

        "サイショームラ.txt",

        "セカンドラ.txt",

        "サードリィ.txt",

        "イーヨン.txt",

        "フィファイナル.txt",

        "サイショームラからセカンドラ.txt",

        "セカンドラからサードリィ(1 in 2).txt",

        "セカンドラからサードリィ(2 in 2).txt",

        "セカンドラからサードリィ(2 in 2) ボス討伐後.txt",

        "サードリィからイーヨン(1 in 2) .txt",

        "サードリィからイーヨン(2 in 2) .txt",

        "イーヨンからフィファイナル(1 in 3).txt",

        "イーヨンからフィファイナル(2 in 3).txt",

        "イーヨンからフィファイナル(3 in 3).txt",

        "イーヨンからフィファイナル(3 in 3)ボス討伐後.txt",

        "戦艦デュートリオン.txt",

        "地獄の門.txt",

        "大氷河期.txt",

        "魔王城.txt",

        "月.txt",

        "黒き月.txt"

    };

    int i;

    int map_count = (int)(sizeof(map_names) / sizeof(map_names[0]));

    int failures = 0;

    for (i = 0; i < map_count; i++) {

        FILE *fp = fopen(map_names[i], "r");

        printf("[INFO] map: checking %s\n", map_names[i]);

        write_test_log("[INFO] map: checking %s", map_names[i]);

        if (fp == NULL) {

            printf("[FAIL] map: %s could not be opened via project_fopen\n",
                   map_names[i]);

            write_test_log(
                "[FAIL] map: %s could not be opened via project_fopen",
                map_names[i]);

            failures++;

        }

        else {

            char line[256];

            int lines = 0;

            while (fgets(line, sizeof(line), fp) != NULL)
                lines++;

            fclose(fp);

            if (lines == 0) {

                printf("[FAIL] map: %s is empty\n", map_names[i]);

                write_test_log("[FAIL] map: %s is empty", map_names[i]);

                failures++;

            }

            else {

                printf("[PASS] map: %s exists and is readable (%d lines)\n",
                       map_names[i], lines);

                write_test_log(
                    "[PASS] map: %s exists and is readable (%d lines)",
                    map_names[i], lines);
            }
        }
    }

    return failures;
}

static int run_test_mode(char *const modes[], int mode_count)

{

    int i;

    int failures = 0;

    int run_all = mode_count == 0;

    automatic_test_mode = 1;

    clear_test_log();

    printf("[INFO] automatic test session started (mode_count=%d)\n",
           mode_count);

    write_test_log("[INFO] automatic test session started (mode_count=%d)",
                   mode_count);

    for (i = 0; i < mode_count; i++) {

        if (strcmp(modes[i], "all") == 0)
            run_all = 1;
    }

    if (run_all) {

        failures += test_battle(20);

        failures += test_level();

        failures += test_csv();

        failures += test_mp3();

        failures += test_map();

    }

    else {

        for (i = 0; i < mode_count; i++) {

            char *argument = strchr(modes[i], ':');

            char *mode = modes[i];

            if (argument != NULL) {

                *argument = '\0';

                argument++;
            }

            if (strcmp(mode, "battle") == 0) {

                failures += test_battle(argument != NULL ? atoi(argument) : 20);

            }

            else if (strcmp(mode, "level") == 0) {

                failures += test_level();

            }

            else if (strcmp(mode, "csv") == 0) {

                failures += test_csv();

            }

            else if (strcmp(mode, "mp3") == 0 || strcmp(mode, "audio") == 0) {

                failures += test_mp3();

            }

            else if (strcmp(mode, "map") == 0) {

                failures += test_map();

            }

            else {

                printf("[FAIL] unknown test mode: %s\n", mode);

                failures++;
            }
        }
    }

    printf("[INFO] test summary: requested_modes=%d, failures=%d\n",

           run_all ? 5 : mode_count, failures);

    write_test_log("[INFO] test summary: requested_modes=%d, failures=%d",

                   run_all ? 5 : mode_count, failures);

    if (failures == 0) {

        printf("[PASS] all requested automatic tests passed\n");

        write_test_log("[PASS] all requested automatic tests passed");

    }

    else {

        printf("[FAIL] %d automatic test(s) failed\n", failures);

        write_test_log("[FAIL] %d automatic test(s) failed", failures);
    }

    return failures == 0 ? 0 : 1;
}

int main(int argc, char *argv[])

{

    int debug_mode = 0;

    configure_console_encoding();

    if (argc >= 2) {

        int test_arg_start = 1;

        if (strcmp(argv[1], "test") == 0)
            test_arg_start = 2;

        if (strcmp(argv[1], "test") == 0 || strcmp(argv[1], "battle") == 0 ||

            strncmp(argv[1], "battle:", 7) == 0 ||

            strcmp(argv[1], "level") == 0 || strcmp(argv[1], "csv") == 0 ||

            strcmp(argv[1], "mp3") == 0 || strcmp(argv[1], "audio") == 0 ||

            strcmp(argv[1], "map") == 0 ||

            strcmp(argv[1], "all") == 0) {

            if (test_arg_start == 2 && argc == 2)
                return run_test_mode(NULL, 0);

            return run_test_mode(&argv[test_arg_start], argc - test_arg_start);
        }

        if (strcmp(argv[1], "help") == 0) {

            printf("Automatic test modes:\n");

            printf("  main.exe test "
                   "[battle[:enemy_id]|level|csv|mp3|audio|map|all]\n");

            printf("  main.exe battle[:enemy_id]\n");

            printf("  main.exe level | csv | mp3 | map | all\n");

            return 0;
        }
    }

    if (argc == 2 && strcmp(argv[1], "1") == 0) {

        debug_mode = 1;
    }

    set_cursor_visible(1);

    if (debug_mode == 1) {

        echof("デバッグモードを有効にしました。");

        strcpy(name, "テスト");

        strcpy(call_name, "テスト");

        level_of_story = 1;

        can_item[1] = 1;

        enter_map_by_name(MAP_FIRST_TOWN, 0);

        debug();

        return 0;
    }

    configure_console_encoding();

    {

        time_t start_time = time(NULL);

        char loaded_map[128] = "";

        int loaded_open_map = 0;

        int loaded_ok = 0;

        echof_skip("セーブデータを読み込みますか？");

        printf("y/n: ");

        scanf(" %c", &user_select);

        while (getchar() != '\n')
            ;

        if (user_select == 'y' || user_select == 'Y') {

            if (load_with_map(loaded_map, sizeof(loaded_map),
                              &loaded_open_map) == 0) {

                loaded_ok = 1;

                if (loaded_open_map == 1 && loaded_map[0] != '\0') {

                    enter_map_by_name(loaded_map, 0);

                }

                else if (story_progress[SP_BOSS_STORM_SPIRIT]) {

                    enter_map_by_name(MAP_FIFTH_TOWN, 0);

                }

                else if (story_progress[SP_BOSS_THUNDER_CORD]) {

                    enter_map_by_name(MAP_FOURTH_TOWN, 0);

                }

                else if (story_progress[SP_BOSS_FLAME_MAGE]) {

                    enter_map_by_name(MAP_THIRD_TOWN, 0);

                }

                else if (story_progress[SP_BOSS_ICE_KNIGHT]) {

                    enter_map_by_name(MAP_SECOND_TOWN, 0);

                }

                else {

                    enter_map_by_name(MAP_FIRST_TOWN, 0);
                }

            }

            else {

                echof(
                    "セーブデータの読み込みに失敗したため、最初から始めます。");
            }
        }

        if (!loaded_ok) {

            set_up();

            prologue();

            story_1();
        }

        echof("ゲーム開始からここまで%d秒経過しました。",
              (int)(time(NULL) - start_time));
    }

    echof("ここまでお疲れ様でした。");

    echof("ゲームを終了します。");

    return 0;
}