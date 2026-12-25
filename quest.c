#include "header.h"

/*
 * クエスト処理システム (quest.c)
 * 外部JSONファイル (quest.json)
 * からクエストデータと独自スクリプト(プログラム)を読み込み実行する。
 *
 * クエスト状態は quest_status 配列に保持します。
 */

#ifdef quest
#undef quest
#endif

/* =========================================================================
 * JSON内の独自スクリプト(DSL) インタプリタ
 * =========================================================================
 * quest.json の "script" 配列に記述された独自の命令列を解釈・実行します。
 *
 * 【記述可能な独自プログラム命令一覧】
 *   ECHO <テキスト>                 : ナレーション音声付きメッセージ表示 (echof)
 *   VOICE <話者名> <テキスト>       : 指定話者の音声付きメッセージ表示 (echof_voice)
 *   VOICE_PARTS <話者名> <p1>|<p2>... : 分割パーツごとの音声付き表示 (echof_voice_parts, 最大16分割)
 *   PRINT <テキスト>                : 改行付き通常表示 (printf)
 *   CLS                             : 画面クリア (cls)
 *   SE <ファイル名>                 : 効果音再生 (play_se)
 *   BGM <ファイル名>                : BGM再生 (play_bgm)
 *   BATTLE <敵ID>                   : 通常戦闘 (result に勝敗格納)
 *   BOSS <敵ID>                     : ボス戦闘 (result に勝敗格納)
 *   SET_STATE <状態値>              : 現在のクエストの進行状態(0:未受注, 1:進行中, 2:完了)を変更
 *   RESET_KILL                      : 現在のクエストの討伐数カウントを 0 にリセット
 *   ADD_MONEY <金額>                : 所持金を増減 (負数で消費)
 *   ADD_EXP <経験値>                : 経験値を加算しレベルアップ判定 (seek_level)
 *   GIVE_ITEM <ID> <個数>           : アイテムを付与 (負数で消費)
 *   GIVE_WEAPON <ID>                : 武器を付与 (can_weapon[ID] = 1)
 *   REMOVE_WEAPON <ID>              : 武器を回収 (装備中なら素手に戻す)
 *   GIVE_MAGIC <ID>                 : 魔法・特技を習得 (can_magics[ID] = 1)
 *   SET_SP <インデックス> <値>      : story_progress[idx] = val
 *   HEAL_FULL                       : HP・MP全回復
 *   ASK_ACCEPT <受諾時セリフ> | <拒否時セリフ>
 *                                   : クエスト受注確認 (yで状態=1・討伐数=0にし受諾時セリフ表示)
 *   IF_STATE <値> ... ENDIF         : 現在のクエスト状態が <値> と一致する場合のみ実行
 *   IF_KILL_REQUIRED ... ENDIF      : quest.json で設定した討伐数を達成したか判定
 *   IF_KILL >= <数> ... ELSE ... ENDIF
 *                                   : 現在のクエスト討伐数が <数> 以上か判定
 *   IF_ITEM <ID> >= <数> ... ELSE ... ENDIF
 *                                   : 指定アイテムの所持数が <数> 以上か判定
 *   IF_WEAPON <ID> >= <数> ... ELSE ... ENDIF
 *                                   : 指定武器を所持しているか判定
 *   IF_MONEY >= <金額> ... ELSE ... ENDIF
 *                                   : 所持金が <金額> 以上か判定
 *   IF_SP <idx> == <値> ... ELSE ... ENDIF
 *                                   : story_progress[idx] が <値> と一致するか判定
 *   IF_RESULT == <値> ... ELSE ... ENDIF
 *                                   : 直前の戦闘結果(result)が <値> と一致するか判定
 *   IF_ACCEPTED ... ELSE ... ENDIF　: 直前の ASK_ACCEPT で受諾したか判定   
 *   END                             : クエストスクリプトの実行を即座に終了
 *
 * 【文字列内の動的変数展開】
 *   {NAME}       -> プレイヤー名 (name)
 *   {CALL_NAME}  -> 呼び名 (call_name)
 *   {KILL}       -> 現在のクエスト討伐数 (quest_kill_count[quest_id])
 *   {KILL_REQUIRED} / {REMAINING_KILLS} -> JSON設定の必要討伐数 / 残り数
 *   {REM_KILL:N} -> 残り討伐数 (N - quest_kill_count[quest_id])
 *   {ITEM:ID}    -> 指定IDのアイテム所持数 (can_item[ID])
 *   {MONEY}      -> 現在の所持金 (money)
 * ========================================================================= */

#define MAX_SCRIPT_LINES 128
#define MAX_LINE_LEN 512
#define MAX_KILL_TARGETS 32
#define MAX_VOICE_PARTS 16

typedef struct {
    int id;
    char title[128];
    char client[128];
    char description[256];
    char condition[256];
    char reward[256];
    int kill_requirement;
    int kill_enemy_ids[MAX_KILL_TARGETS];
    size_t kill_enemy_count;
    char kill_name[64];
    char script[MAX_SCRIPT_LINES][MAX_LINE_LEN];
    int script_count;
} QuestData;

/* JSON文字列のエスケープ解除 */
static void json_unescape(const char* src, char* dst, size_t dst_size) {
    size_t si = 0, di = 0;
    while (src[si] != '\0' && di + 1 < dst_size) {
        if (src[si] == '\\' && src[si + 1] != '\0') {
            si++;
            switch (src[si]) {
            case 'n':
                dst[di++] = '\n';
                break;
            case 'r':
                dst[di++] = '\r';
                break;
            case 't':
                dst[di++] = '\t';
                break;
            case '"':
                dst[di++] = '"';
                break;
            case '\\':
                dst[di++] = '\\';
                break;
            default:
                dst[di++] = src[si];
                break;
            }
            si++;
        } else {
            dst[di++] = src[si++];
        }
    }
    dst[di] = '\0';
}

/* JSONオブジェクト内の指定キー(文字列値)を抽出 */
static int json_extract_string(const char* obj_start, const char* obj_end, const char* key, char* out,
                               size_t out_size) {
    char pattern[128];
    const char* p;
    const char* q;
    char raw[1024];
    size_t len = 0;

    snprintf(pattern, sizeof(pattern), "\"%s\"", key);
    p = strstr(obj_start, pattern);
    if (!p || p >= obj_end)
        return 0;
    p += strlen(pattern);
    while (p < obj_end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == ':'))
        p++;
    if (p >= obj_end || *p != '"')
        return 0;
    p++;
    q = p;
    while (q < obj_end) {
        if (*q == '\\' && (q + 1) < obj_end) {
            if (len + 2 < sizeof(raw)) {
                raw[len++] = *q;
                raw[len++] = *(q + 1);
            }
            q += 2;
        } else if (*q == '"') {
            break;
        } else {
            if (len + 1 < sizeof(raw))
                raw[len++] = *q;
            q++;
        }
    }
    raw[len] = '\0';
    json_unescape(raw, out, out_size);
    return 1;
}

/* JSONオブジェクト内の指定キー(整数値)を抽出 */
static int json_extract_int(const char* obj_start, const char* obj_end, const char* key, int* out_val) {
    char pattern[128];
    const char* p;

    snprintf(pattern, sizeof(pattern), "\"%s\"", key);
    p = strstr(obj_start, pattern);
    if (!p || p >= obj_end)
        return 0;
    p += strlen(pattern);
    while (p < obj_end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == ':'))
        p++;
    if (p >= obj_end)
        return 0;
    *out_val = atoi(p);
    return 1;
}

static int json_extract_int_array(const char* obj_start, const char* obj_end, const char* key,
                                  int values[], size_t max_values, size_t* out_count) {
    char pattern[128];
    const char* p;
    const char* arr_end;
    char* value_end;
    size_t count = 0;

    snprintf(pattern, sizeof(pattern), "\"%s\"", key);
    p = strstr(obj_start, pattern);
    if (!p || p >= obj_end)
        return 0;
    p += strlen(pattern);
    while (p < obj_end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == ':'))
        p++;
    if (p >= obj_end || *p != '[')
        return 0;
    arr_end = strchr(p, ']');
    if (!arr_end || arr_end > obj_end)
        return 0;
    p++;

    while (p < arr_end) {
        long value;
        while (p < arr_end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n'))
            p++;
        if (p >= arr_end)
            break;
        if (*p < '0' || *p > '9')
            return 0;
        value = strtol(p, &value_end, 10);
        if (value_end == p || value_end > arr_end || value > 2147483647L || count >= max_values)
            return 0;
        values[count++] = (int)value;
        p = value_end;
        while (p < arr_end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n'))
            p++;
        if (p < arr_end) {
            if (*p != ',')
                return 0;
            p++;
            while (p < arr_end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n'))
                p++;
            if (p >= arr_end)
                return 0;
        }
    }

    *out_count = count;
    return 1;
}

/* JSONオブジェクト内の "script": [ ... ] 配列を抽出 */
static int json_extract_script_array(const char* obj_start, const char* obj_end, QuestData* qdata) {
    const char* p = strstr(obj_start, "\"script\"");
    const char* arr_end;
    char raw[MAX_LINE_LEN];
    size_t len;

    qdata->script_count = 0;
    if (!p || p >= obj_end)
        return 0;
    p = strchr(p, '[');
    if (!p || p >= obj_end)
        return 0;
    p++;
    arr_end = strchr(p, ']');
    if (!arr_end || arr_end > obj_end)
        return 0;

    while (p < arr_end && qdata->script_count < MAX_SCRIPT_LINES) {
        while (p < arr_end && *p != '"')
            p++;
        if (p >= arr_end)
            break;
        p++;
        len = 0;
        while (p < arr_end) {
            if (*p == '\\' && (p + 1) < arr_end) {
                if (len + 2 < sizeof(raw)) {
                    raw[len++] = *p;
                    raw[len++] = *(p + 1);
                }
                p += 2;
            } else if (*p == '"') {
                p++;
                break;
            } else {
                if (len + 1 < sizeof(raw))
                    raw[len++] = *p;
                p++;
            }
        }
        raw[len] = '\0';
        json_unescape(raw, qdata->script[qdata->script_count], MAX_LINE_LEN);
        qdata->script_count++;
    }

    return 1;
}

/* quest.json から指定した quest_id のデータを読み込む */
static int load_quest_from_json(int quest_id, QuestData* out_quest) {
    FILE* fp = fopen("quest.json", "r");
    char* buffer;
    long file_size;
    const char* cursor;
    size_t read_bytes;
    const char* quests_key;
    int has_kill_requirement;

    if (fp == NULL) {
        log_error("QUEST", "cannot open quest.json");
        return 0;
    }
    fseek(fp, 0, SEEK_END);
    file_size = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (file_size <= 0) {
        fclose(fp);
        return 0;
    }
    buffer = (char*)malloc((size_t)file_size + 1);
    if (!buffer) {
        fclose(fp);
        return 0;
    }
    read_bytes = fread(buffer, 1, (size_t)file_size, fp);
    buffer[read_bytes] = '\0';
    fclose(fp);

    memset(out_quest, 0, sizeof(QuestData));
    cursor = buffer;
    quests_key = strstr(cursor, "\"quests\"");
    if (quests_key)
        cursor = quests_key;

    while ((cursor = strchr(cursor, '{')) != NULL) {
        int brace_depth = 0;
        int in_string = 0;
        int id = -1;
        const char* p = cursor;
        const char* obj_end = NULL;

        while (*p != '\0') {
            if (*p == '\\' && in_string && *(p + 1) != '\0') {
                p += 2;
                continue;
            }
            if (*p == '"') {
                in_string = !in_string;
            } else if (!in_string) {
                if (*p == '{')
                    brace_depth++;
                else if (*p == '}') {
                    brace_depth--;
                    if (brace_depth == 0) {
                        obj_end = p;
                        break;
                    }
                }
            }
            p++;
        }
        if (!obj_end)
            break;

        id = -1;
        if (json_extract_int(cursor, obj_end, "id", &id) && id == quest_id) {
            out_quest->id = id;
            json_extract_string(cursor, obj_end, "title", out_quest->title, sizeof(out_quest->title));
            json_extract_string(cursor, obj_end, "client", out_quest->client, sizeof(out_quest->client));
            json_extract_string(cursor, obj_end, "description", out_quest->description, sizeof(out_quest->description));
            json_extract_string(cursor, obj_end, "condition", out_quest->condition, sizeof(out_quest->condition));
            json_extract_string(cursor, obj_end, "reward", out_quest->reward, sizeof(out_quest->reward));
            has_kill_requirement = json_extract_int(cursor, obj_end, "kill_requirement", &out_quest->kill_requirement);
            if (has_kill_requirement && out_quest->kill_requirement > 0 &&
                (!json_extract_int_array(cursor, obj_end, "kill_enemy_ids", out_quest->kill_enemy_ids,
                                         MAX_KILL_TARGETS, &out_quest->kill_enemy_count) ||
                 out_quest->kill_enemy_count == 0 ||
                 !json_extract_string(cursor, obj_end, "kill_name", out_quest->kill_name,
                                      sizeof(out_quest->kill_name)) ||
                 out_quest->kill_name[0] == '\0')) {
                free(buffer);
                log_error("QUEST", "invalid kill configuration for quest %d", quest_id);
                return 0;
            }
            json_extract_script_array(cursor, obj_end, out_quest);
            free(buffer);
            return 1;
        }
        cursor = obj_end + 1;
    }

    free(buffer);
    return 0;
}

/* テキスト内のプレースホルダ ({KILL}, {REM_KILL:3}, {ITEM:19}, {NAME} 等) を展開 */
static void expand_quest_variables(const QuestData* qdata, const char* src, char* dst, size_t dst_size) {
    int quest_id = qdata->id;
    size_t si = 0, di = 0;

    while (src[si] != '\0' && di + 1 < dst_size) {
        if (src[si] == '{') {
            const char* close = strchr(src + si, '}');
            if (close != NULL) {
                char token[64];
                size_t tlen = (size_t)(close - (src + si + 1));
                if (tlen < sizeof(token)) {
                    char replacement[256] = "";
                    int matched = 1;
                    strncpy(token, src + si + 1, tlen);
                    token[tlen] = '\0';

                    if (strcmp(token, "NAME") == 0) {
                        snprintf(replacement, sizeof(replacement), "%s", name);
                    } else if (strcmp(token, "CALL_NAME") == 0) {
                        snprintf(replacement, sizeof(replacement), "%s", call_name);
                    } else if (strcmp(token, "KILL") == 0) {
                        snprintf(replacement, sizeof(replacement), "%d", quest_kill_count[quest_id]);
                    } else if (strcmp(token, "KILL_REQUIRED") == 0) {
                        snprintf(replacement, sizeof(replacement), "%d", qdata->kill_requirement);
                    } else if (strcmp(token, "REMAINING_KILLS") == 0) {
                        int remaining = qdata->kill_requirement - quest_kill_count[quest_id];
                        if (remaining < 0)
                            remaining = 0;
                        snprintf(replacement, sizeof(replacement), "%d", remaining);
                    } else if (strncmp(token, "REM_KILL:", 9) == 0) {
                        int target = atoi(token + 9);
                        int rem = target - quest_kill_count[quest_id];
                        if (rem < 0)
                            rem = 0;
                        snprintf(replacement, sizeof(replacement), "%d", rem);
                    } else if (strncmp(token, "ITEM:", 5) == 0) {
                        int item_id = atoi(token + 5);
                        int count = (item_id >= 0 && item_id < 1000) ? can_item[item_id] : 0;
                        snprintf(replacement, sizeof(replacement), "%d", count);
                    } else if (strcmp(token, "MONEY") == 0) {
                        snprintf(replacement, sizeof(replacement), "%d", money);
                    } else {
                        matched = 0;
                    }

                    if (matched) {
                        size_t rlen = strlen(replacement);
                        if (di + rlen < dst_size) {
                            strcpy(dst + di, replacement);
                            di += rlen;
                        }
                        si = (size_t)(close - src) + 1;
                        continue;
                    }
                }
            }
        }
        dst[di++] = src[si++];
    }
    dst[di] = '\0';
}

/* "VOICE <話者名> <テキスト>" の引数を分割する */
static int parse_voice_command_args(const char* args_str, char* voice_name, size_t voice_size,
                                    const char** out_text) {
    size_t i = 0;
    if (args_str == NULL || voice_name == NULL || voice_size == 0 || out_text == NULL) {
        return 0;
    }
    while (*args_str == ' ' || *args_str == '\t') {
        args_str++;
    }
    if (*args_str == '\0') {
        return 0;
    }
    while (args_str[i] != '\0' && args_str[i] != ' ' && args_str[i] != '\t') {
        if (i + 1 < voice_size) {
            voice_name[i] = args_str[i];
        }
        i++;
    }
    voice_name[(i < voice_size) ? i : (voice_size - 1)] = '\0';

    while (args_str[i] == ' ' || args_str[i] == '\t') {
        i++;
    }
    *out_text = args_str + i;
    return voice_name[0] != '\0';
}

/* "VOICE_PARTS <話者名> <part0>|<part1>|..." を実行する */
static void exec_voice_parts_command(const QuestData* qdata, const char* args_str) {
    char voice_name[64];
    const char* raw_parts_str = NULL;
    char raw_copy[MAX_LINE_LEN];
    char expanded[MAX_VOICE_PARTS][256];
    int part_count = 0;
    char* cur;

    if (!parse_voice_command_args(args_str, voice_name, sizeof(voice_name), &raw_parts_str)) {
        log_error("QUEST", "invalid VOICE_PARTS syntax in quest %d: %s", qdata->id, args_str);
        return;
    }

    snprintf(raw_copy, sizeof(raw_copy), "%s", raw_parts_str);
    cur = raw_copy;
    while (cur != NULL && part_count < MAX_VOICE_PARTS) {
        char* sep = strchr(cur, '|');
        if (sep != NULL) {
            *sep = '\0';
        }
        expand_quest_variables(qdata, cur, expanded[part_count], sizeof(expanded[part_count]));
        part_count++;
        cur = (sep != NULL) ? (sep + 1) : NULL;
    }

    if (part_count <= 0) {
        return;
    }

    /* echof_voice_parts(voice_name, part_count, part0, part1, ...) */
    switch (part_count) {
    case 1:  echof_voice_parts(voice_name, 1, expanded[0]); break;
    case 2:  echof_voice_parts(voice_name, 2, expanded[0], expanded[1]); break;
    case 3:  echof_voice_parts(voice_name, 3, expanded[0], expanded[1], expanded[2]); break;
    case 4:  echof_voice_parts(voice_name, 4, expanded[0], expanded[1], expanded[2], expanded[3]); break;
    case 5:  echof_voice_parts(voice_name, 5, expanded[0], expanded[1], expanded[2], expanded[3], expanded[4]); break;
    case 6:  echof_voice_parts(voice_name, 6, expanded[0], expanded[1], expanded[2], expanded[3], expanded[4], expanded[5]); break;
    case 7:  echof_voice_parts(voice_name, 7, expanded[0], expanded[1], expanded[2], expanded[3], expanded[4], expanded[5], expanded[6]); break;
    case 8:  echof_voice_parts(voice_name, 8, expanded[0], expanded[1], expanded[2], expanded[3], expanded[4], expanded[5], expanded[6], expanded[7]); break;
    case 9:  echof_voice_parts(voice_name, 9, expanded[0], expanded[1], expanded[2], expanded[3], expanded[4], expanded[5], expanded[6], expanded[7], expanded[8]); break;
    case 10: echof_voice_parts(voice_name, 10, expanded[0], expanded[1], expanded[2], expanded[3], expanded[4], expanded[5], expanded[6], expanded[7], expanded[8], expanded[9]); break;
    case 11: echof_voice_parts(voice_name, 11, expanded[0], expanded[1], expanded[2], expanded[3], expanded[4], expanded[5], expanded[6], expanded[7], expanded[8], expanded[9], expanded[10]); break;
    case 12: echof_voice_parts(voice_name, 12, expanded[0], expanded[1], expanded[2], expanded[3], expanded[4], expanded[5], expanded[6], expanded[7], expanded[8], expanded[9], expanded[10], expanded[11]); break;
    case 13: echof_voice_parts(voice_name, 13, expanded[0], expanded[1], expanded[2], expanded[3], expanded[4], expanded[5], expanded[6], expanded[7], expanded[8], expanded[9], expanded[10], expanded[11], expanded[12]); break;
    case 14: echof_voice_parts(voice_name, 14, expanded[0], expanded[1], expanded[2], expanded[3], expanded[4], expanded[5], expanded[6], expanded[7], expanded[8], expanded[9], expanded[10], expanded[11], expanded[12], expanded[13]); break;
    case 15: echof_voice_parts(voice_name, 15, expanded[0], expanded[1], expanded[2], expanded[3], expanded[4], expanded[5], expanded[6], expanded[7], expanded[8], expanded[9], expanded[10], expanded[11], expanded[12], expanded[13], expanded[14]); break;
    default: echof_voice_parts(voice_name, 16, expanded[0], expanded[1], expanded[2], expanded[3], expanded[4], expanded[5], expanded[6], expanded[7], expanded[8], expanded[9], expanded[10], expanded[11], expanded[12], expanded[13], expanded[14], expanded[15]); break;
    }
}

/* 現在の行位置から対応する ELSE または ENDIF までジャンプする */
static int jump_to_else_or_endif(const QuestData* qdata, int current_pc, int stop_at_else) {
    int depth = 1;
    int pc = current_pc + 1;

    while (pc < qdata->script_count) {
        const char* line = qdata->script[pc];
        while (*line == ' ' || *line == '\t')
            line++;
        if (strncmp(line, "IF_", 3) == 0) {
            depth++;
        } else if (strncmp(line, "ELSE", 4) == 0 && (line[4] == '\0' || line[4] == ' ')) {
            if (depth == 1 && stop_at_else) {
                return pc;
            }
        } else if (strncmp(line, "ENDIF", 5) == 0) {
            depth--;
            if (depth == 0) {
                return pc;
            }
        }
        pc++;
    }
    return qdata->script_count - 1;
}

/* クエストの独自プログラム(スクリプト)を実行する仮想マシン */
static int execute_quest_script(const QuestData* qdata) {
    int pc = 0;
    int last_ask_accepted = 0; /* 1: 直前のASK_ACCEPTで受諾, 0: 拒否 */
    int quest_id = qdata->id;

    while (pc < qdata->script_count) {
        const char* raw_line = qdata->script[pc];
        while (*raw_line == ' ' || *raw_line == '\t')
            raw_line++;

        /* 空行・コメント行スキップ */
        if (*raw_line == '\0' || *raw_line == '#' || strncmp(raw_line, "//", 2) == 0) {
            pc++;
            continue;
        }

        /* 制御構文: ELSE / ENDIF */
        if (strncmp(raw_line, "ELSE", 4) == 0 && (raw_line[4] == '\0' || raw_line[4] == ' ')) {
            pc = jump_to_else_or_endif(qdata, pc, 0) + 1;
            continue;
        }
        if (strncmp(raw_line, "ENDIF", 5) == 0) {
            pc++;
            continue;
        }
        if (strcmp(raw_line, "END") == 0) {
            break;
        }
        if (strcmp(raw_line, "IF_KILL_REQUIRED") == 0) {
            if (quest_kill_count[quest_id] >= qdata->kill_requirement) {
                pc++;
            } else {
                pc = jump_to_else_or_endif(qdata, pc, 1) + 1;
            }
            continue;
        }
        if (strncmp(raw_line, "IF_STATE ", 9) == 0) {
            int expected = atoi(raw_line + 9);
            if (quest_status[quest_id] == expected) {
                pc++;
            } else {
                pc = jump_to_else_or_endif(qdata, pc, 1) + 1;
            }
            continue;
        }
        if (strncmp(raw_line, "IF_KILL >= ", 11) == 0) {
            int req = atoi(raw_line + 11);
            if (quest_kill_count[quest_id] >= req) {
                pc++;
            } else {
                pc = jump_to_else_or_endif(qdata, pc, 1) + 1;
            }
            continue;
        }
        if (strncmp(raw_line, "IF_ITEM ", 8) == 0) {
            int item_id = 0, req = 0;
            if (sscanf(raw_line + 8, "%d >= %d", &item_id, &req) == 2) {
                int has = (item_id >= 0 && item_id < 1000) ? can_item[item_id] : 0;
                if (has >= req) {
                    pc++;
                } else {
                    pc = jump_to_else_or_endif(qdata, pc, 1) + 1;
                }
                continue;
            }
        }
        if (strncmp(raw_line, "IF_WEAPON ", 10) == 0) {
            int w_id = 0, req = 0;
            if (sscanf(raw_line + 10, "%d >= %d", &w_id, &req) == 2) {
                int has = (w_id >= 0 && w_id < 1000) ? can_weapon[w_id] : 0;
                if (has >= req) {
                    pc++;
                } else {
                    pc = jump_to_else_or_endif(qdata, pc, 1) + 1;
                }
                continue;
            }
        }
        if (strncmp(raw_line, "IF_MONEY >= ", 12) == 0) {
            int req = atoi(raw_line + 12);
            if (money >= req) {
                pc++;
            } else {
                pc = jump_to_else_or_endif(qdata, pc, 1) + 1;
            }
            continue;
        }
        if (strncmp(raw_line, "IF_SP ", 6) == 0) {
            int idx = 0, val = 0;
            if (sscanf(raw_line + 6, "%d == %d", &idx, &val) == 2) {
                int cur = (idx >= 0 && idx < 100) ? story_progress[idx] : 0;
                if (cur == val) {
                    pc++;
                } else {
                    pc = jump_to_else_or_endif(qdata, pc, 1) + 1;
                }
                continue;
            }
        }
        if (strncmp(raw_line, "IF_RESULT == ", 13) == 0) {
            int val = atoi(raw_line + 13);
            if (result == val) {
                pc++;
            } else {
                pc = jump_to_else_or_endif(qdata, pc, 1) + 1;
            }
            continue;
        }

        /* アクション命令 */
        if (strncmp(raw_line, "VOICE_PARTS ", 12) == 0) {
            exec_voice_parts_command(qdata, raw_line + 12);
        } else if (strncmp(raw_line, "VOICE ", 6) == 0) {
            char voice_name[64];
            const char* raw_text = NULL;
            if (parse_voice_command_args(raw_line + 6, voice_name, sizeof(voice_name), &raw_text)) {
                char msg[1024];
                expand_quest_variables(qdata, raw_text, msg, sizeof(msg));
                echof_voice(voice_name, "%s\n", msg);
            } else {
                log_error("QUEST", "invalid VOICE syntax in quest %d: %s", quest_id, raw_line);
            }
        } else if (strncmp(raw_line, "ECHO ", 5) == 0) {
            char msg[1024];
            expand_quest_variables(qdata, raw_line + 5, msg, sizeof(msg));
            echof("%s\n", msg);
        } else if (strncmp(raw_line, "PRINT ", 6) == 0) {
            char msg[1024];
            expand_quest_variables(qdata, raw_line + 6, msg, sizeof(msg));
            printf("%s\n", msg);
        } else if (strcmp(raw_line, "SHOW_INFO") == 0) {
            char condition[256];
            printf("\nクエストNO.%d %s\n", qdata->id, qdata->title);
            if (qdata->description[0] != '\0')
                printf("クエスト内容: %s\n", qdata->description);
            if (qdata->condition[0] != '\0') {
                expand_quest_variables(qdata, qdata->condition, condition, sizeof(condition));
                printf("達成条件: %s\n", condition);
            }
            if (qdata->reward[0] != '\0')
                printf("報酬: %s\n", qdata->reward);
        } else if (strcmp(raw_line, "CLS") == 0) {
            cls();
        } else if (strncmp(raw_line, "SE ", 3) == 0) {
            play_se(raw_line + 3);
        } else if (strncmp(raw_line, "BGM ", 4) == 0) {
            play_bgm(raw_line + 4);
        } else if (strncmp(raw_line, "BATTLE ", 7) == 0) {
            int enemy_id = atoi(raw_line + 7);
            result = battle(enemy_id);
        } else if (strncmp(raw_line, "BOSS ", 5) == 0) {
            int boss_id = atoi(raw_line + 5);
            result = battle_boss(boss_id);
        } else if (strncmp(raw_line, "SET_STATE ", 10) == 0) {
            quest_status[quest_id] = atoi(raw_line + 10);
        } else if (strcmp(raw_line, "RESET_KILL") == 0) {
            quest_kill_count[quest_id] = 0;
        } else if (strncmp(raw_line, "ADD_MONEY ", 10) == 0) {
            money += atoi(raw_line + 10);
            if (money < 0)
                money = 0;
        } else if (strncmp(raw_line, "ADD_EXP ", 8) == 0) {
            player_exp += atoi(raw_line + 8);
            seek_level();
        } else if (strncmp(raw_line, "GIVE_ITEM ", 10) == 0) {
            int item_id = 0, count = 0;
            if (sscanf(raw_line + 10, "%d %d", &item_id, &count) == 2) {
                if (item_id >= 0 && item_id < 1000) {
                    can_item[item_id] += count;
                    if (can_item[item_id] < 0)
                        can_item[item_id] = 0;
                }
            }
        } else if (strncmp(raw_line, "GIVE_WEAPON ", 12) == 0) {
            int w_id = atoi(raw_line + 12);
            if (w_id >= 0 && w_id < 1000) {
                can_weapon[w_id] = 1;
            }
        } else if (strncmp(raw_line, "REMOVE_WEAPON ", 14) == 0) {
            int w_id = atoi(raw_line + 14);
            if (w_id >= 0 && w_id < 1000) {
                can_weapon[w_id] = 0;
                if (current_weapon_id == w_id) {
                    current_weapon_id = 0;
                    sum_ap = ap;
                }
            }
        } else if (strncmp(raw_line, "GIVE_MAGIC ", 11) == 0) {
            int m_id = atoi(raw_line + 11);
            if (m_id >= 0 && m_id < 1000) {
                can_magics[m_id] = 1;
            }
        } else if (strncmp(raw_line, "SET_SP ", 7) == 0) {
            int idx = 0, val = 0;
            if (sscanf(raw_line + 7, "%d %d", &idx, &val) == 2) {
                if (idx >= 0 && idx < 100) {
                    story_progress[idx] = val;
                }
            }
        } else if (strcmp(raw_line, "HEAL_FULL") == 0) {
            player_rest_hp = player_max_hp;
            player_rest_mp = player_max_mp;
        } else if (strcmp(raw_line, "ASK_ACCEPT") == 0 || strncmp(raw_line, "ASK_ACCEPT ", 11) == 0) {
            char buf[1024] = "";
            char* sep = NULL;
            char ans;

            last_ask_accepted = 0;

            if (strncmp(raw_line, "ASK_ACCEPT ", 11) == 0) {
                strncpy(buf, raw_line + 11, sizeof(buf) - 1);
                buf[sizeof(buf) - 1] = '\0';
                sep = strchr(buf, '|');
                if (sep) {
                    *sep = '\0';
                    sep++;
                    while (*sep == ' ')
                        sep++;
                }
            }

            do {
                printf("このクエストを受けますか？ (y/n):");
                if (scanf(" %c", &ans) != 1) {
                    wait_for_input_line();
                    ans = 'n';
                }
                else {
                    wait_for_input_line();
                }
            } while (ans != 'y' && ans != 'Y' && ans != 'n' && ans != 'N');

            if (ans == 'y' || ans == 'Y') {
                last_ask_accepted = 1;
                quest_status[quest_id] = 1;
                quest_kill_count[quest_id] = 0;
                if (buf[0] != '\0') {
                    char msg[512];
                    expand_quest_variables(qdata, buf, msg, sizeof(msg));
                    echof("%s\n", msg);
                }
            }
            else {
                last_ask_accepted = 0;
                if (sep && sep[0] != '\0') {
                    char msg[512];
                    expand_quest_variables(qdata, sep, msg, sizeof(msg));
                    echof("%s\n", msg);
                }
            }
        }else if (strcmp(raw_line, "IF_ACCEPTED") == 0) {
            if (last_ask_accepted) {
                pc++;
            } else {
                pc = jump_to_else_or_endif(qdata, pc, 1) + 1;
            }
            continue;
        } else {
            log_error("QUEST", "unknown script command in quest %d: %s", quest_id, raw_line);
        }

        pc++;
    }

    return quest_status[quest_id];
}

/* =========================================================================
 * 外部公開関数: 指定した quest_id のクエストを実行する
 * 戻り値: 実行後のクエスト状態 (0:未受注, 1:進行中, 2:完了, -1:エラー)
 * ========================================================================= */
int quest(int quest_id) {
    QuestData qdata;
    int res;

    if (quest_id < 0 || quest_id >= 100) {
        log_error("QUEST", "invalid quest_id: %d", quest_id);
        return -1;
    }
    if (!load_quest_from_json(quest_id, &qdata)) {
        echof("クエストデータ(ID:%d)が見つかりませんでした。\n", quest_id);
        return -1;
    }

    res = execute_quest_script(&qdata);
    auto_save(is_currently_in_map, current_active_map);
    return res;
}

void check_quest_kill(int enemy_id) {
    int quest_id;

    for (quest_id = 0; quest_id < 100; quest_id++) {
        QuestData qdata;
        size_t i;
        int target_matches = 0;

        if (quest_status[quest_id] != 1)
            continue;
        if (!load_quest_from_json(quest_id, &qdata))
            continue;
        if (qdata.kill_requirement <= 0 || qdata.kill_name[0] == '\0' ||
            quest_kill_count[quest_id] >= qdata.kill_requirement)
            continue;

        for (i = 0; i < qdata.kill_enemy_count; i++) {
            if (qdata.kill_enemy_ids[i] == enemy_id) {
                target_matches = 1;
                break;
            }
        }

        if (target_matches) {
            quest_kill_count[quest_id]++;
            echof("%s討伐数%d/%d\n", qdata.kill_name,
                  quest_kill_count[quest_id], qdata.kill_requirement);
        }
    }
}