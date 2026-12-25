#define _CRT_SECURE_NO_WARNINGS
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

typedef struct {
    const char* name;
    int speaker_id;
    double speed_scale;
    double pitch_scale;
    double intonation_scale;
    double volume_scale;
} VoicePreset;

/* sys.c の init_story_voices() / lookup_aivis_speaker_id() と完全一致させる */
static const VoicePreset g_voices[] = {
    { "ナレーション", 1325133120, 1.19, -0.06, 0.00, 1.00 }, /* 花音 / ノーマル */
    { "勇者",          888753760, 1.08,  0.04, 1.15, 1.00 }, /* まお / ノーマル */
    { "母",           1878365376, 0.96, -0.15, 0.00, 1.56 }, /* コハク / ノーマル */
    { "父",           1310138979, 0.78, -0.10, 0.70, 1.15 }, /* 阿井田 茂 / ノーマル (※sys.c側で澤原玄二郎ID未登録のため合わせる場合要確認) */
    { "長老",          391794336, 0.78, -0.10, 0.75, 1.10 }, /* ろてじん / ノーマル */
    { "魔王",         1310138981, 1.24,  0.08, 1.40, 1.15 }, /* 阿井田 茂 / Shout */
    { "ボス",         1310138976, 0.78, -0.10, 0.70, 1.15 }, /* 阿井田 茂 / ノーマル */
    { "村人",         1878365376, 1.16,  0.06, 1.25, 1.00 }, /* コハク / ノーマル */
};

static const VoicePreset* find_voice(const char* name) {
    size_t i;
    for (i = 0; i < sizeof(g_voices) / sizeof(g_voices[0]); i++) {
        if (strcmp(g_voices[i].name, name) == 0) {
            return &g_voices[i];
        }
    }
    return &g_voices[0]; /* 未知の話者はナレーションにフォールバック */
}

static unsigned long fnv1a_32(const char* data, size_t len) {
    unsigned long h = 2166136261UL;
    size_t i;
    for (i = 0; i < len; i++) {
        h ^= (unsigned char)data[i];
        h *= 16777619UL;
    }
    return h;
}

static int aivis_engine_ready(void) {
    return system("curl.exe -s -f --max-time 1 http://127.0.0.1:10101/version >nul 2>nul") == 0;
}

static int ensure_aivis_engine_running(HANDLE* out_proc) {
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    char full_exe[MAX_PATH];
    char full_dir[MAX_PATH];
    char cmd_line[MAX_PATH * 2];
    DWORD start_tick;

    *out_proc = NULL;
    if (aivis_engine_ready()) {
        return 1;
    }
    if (GetFullPathNameA("AivisSpeech-Engine\\run.exe", sizeof(full_exe), full_exe, NULL) == 0 ||
        GetFileAttributesA(full_exe) == INVALID_FILE_ATTRIBUTES) {
        fprintf(stderr, "[ERROR] AivisSpeech-Engine\\run.exe が見つかりません\n");
        return 0;
    }
    if (GetFullPathNameA("AivisSpeech-Engine", sizeof(full_dir), full_dir, NULL) == 0) {
        fprintf(stderr, "[ERROR] AivisSpeech-Engine ディレクトリを解決できません\n");
        return 0;
    }
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    ZeroMemory(&pi, sizeof(pi));
    snprintf(cmd_line, sizeof(cmd_line), "\"%s\"", full_exe);
    if (!CreateProcessA(full_exe, cmd_line, NULL, NULL, FALSE,
                        CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP, NULL, full_dir, &si, &pi)) {
        fprintf(stderr, "[ERROR] run.exe の起動に失敗しました (err=%lu)\n", GetLastError());
        return 0;
    }
    CloseHandle(pi.hThread);
    *out_proc = pi.hProcess;
    printf("[INFO] AivisSpeech-Engine の起動待機中...\n");
    start_tick = GetTickCount();
    while (GetTickCount() - start_tick < 60000) {
        if (aivis_engine_ready()) {
            printf("[INFO] AivisSpeech-Engine 起動完了\n");
            return 1;
        }
        Sleep(500);
    }
    fprintf(stderr, "[ERROR] タイムアウト内にエンジンが応答しませんでした\n");
    return 0;
}

static void write_utf8_field(FILE* fp, const char* text) {
    int wlen, u8len;
    wchar_t* wstr;
    char* u8str;
    wlen = MultiByteToWideChar(932, 0, text, -1, NULL, 0);
    if (wlen <= 0) return;
    wstr = (wchar_t*)malloc((size_t)wlen * sizeof(wchar_t));
    if (wstr == NULL) return;
    MultiByteToWideChar(932, 0, text, -1, wstr, wlen);
    u8len = WideCharToMultiByte(CP_UTF8, 0, wstr, -1, NULL, 0, NULL, NULL);
    u8str = (char*)malloc((size_t)u8len);
    if (u8str != NULL) {
        WideCharToMultiByte(CP_UTF8, 0, wstr, -1, u8str, u8len, NULL, NULL);
        fwrite(u8str, 1, (size_t)(u8len - 1), fp);
        free(u8str);
    }
    free(wstr);
}

/* 重複排除用ハッシュセット */
#define MAX_SEEN_HASHES 16384
static unsigned long g_seen_hashes[MAX_SEEN_HASHES];
static int g_seen_count = 0;

static int is_hash_seen(unsigned long h) {
    int i;
    for (i = 0; i < g_seen_count; i++) {
        if (g_seen_hashes[i] == h) return 1;
    }
    if (g_seen_count < MAX_SEEN_HASHES) {
        g_seen_hashes[g_seen_count++] = h;
    }
    return 0;
}

static void clean_text_for_tts(const char* src, char* dst, size_t dst_size) {
    size_t i, j = 0;
    for (i = 0; src[i] != '\0' && j + 1 < dst_size; i++) {
        if (src[i] == '\r' || src[i] == '\n') continue;
        dst[j++] = src[i];
    }
    dst[j] = '\0';
}

static int queue_item(FILE* job_fp, const char* voice_name, const char* raw_text, int* skipped, int* queued) {
    const VoicePreset* voice;
    char text[1024];
    char key_buf[1280];
    char wav_path[MAX_PATH];
    unsigned long h;

    if (raw_text == NULL || raw_text[0] == '\0') return 0;
    clean_text_for_tts(raw_text, text, sizeof(text));
    if (text[0] == '\0') return 0;

    voice = find_voice(voice_name);
    snprintf(key_buf, sizeof(key_buf), "%d|%.3f|%.3f|%.3f|%.3f|%s",
             voice->speaker_id, voice->speed_scale, voice->pitch_scale,
             voice->intonation_scale, voice->volume_scale, text);
    h = fnv1a_32(key_buf, strlen(key_buf));

    if (is_hash_seen(h)) return 0;

    snprintf(wav_path, sizeof(wav_path), "aivis_cache\\%08lX.wav", h);
    if (GetFileAttributesA(wav_path) != INVALID_FILE_ATTRIBUTES) {
        (*skipped)++;
        return 0;
    }

    fprintf(job_fp, "%d\t%.3f\t%.3f\t%.3f\t%.3f\t%s\t",
            voice->speaker_id, voice->speed_scale, voice->pitch_scale,
            voice->intonation_scale, voice->volume_scale, wav_path);
    write_utf8_field(job_fp, text);
    fputc('\n', job_fp);
    (*queued)++;
    return 1;
}

/* {NAME} や {KILL} などのプレースホルダで分割してキュー登録 */
static void queue_text_split_placeholders(FILE* job_fp, const char* voice_name, const char* text, int* skipped, int* queued) {
    const char* p = text;
    char part[1024];
    while (*p != '\0') {
        const char* open = strchr(p, '{');
        if (open == NULL) {
            queue_item(job_fp, voice_name, p, skipped, queued);
            break;
        }
        if (open > p) {
            size_t len = (size_t)(open - p);
            if (len >= sizeof(part)) len = sizeof(part) - 1;
            memcpy(part, p, len);
            part[len] = '\0';
            queue_item(job_fp, voice_name, part, skipped, queued);
        }
        const char* close = strchr(open, '}');
        if (close == NULL) break;
        p = close + 1;
    }
}

/* =========================================================================
 * 1. CSVファイルから名前を抽出 (アイテム.csv, 武器.csv, 敵.csv, 技一覧.csv)
 * ========================================================================= */
static FILE* open_project_csv(const char* filename) {
    char path[256];
    FILE* fp;
    snprintf(path, sizeof(path), "csv/%s", filename);
    fp = fopen(path, "r");
    if (fp != NULL) return fp;
    return fopen(filename, "r");
}

static void collect_from_csv_column(FILE* job_fp, const char* filename, int target_col, int* skipped, int* queued) {
    FILE* fp = open_project_csv(filename);
    char line[1024];
    int count = 0;

    if (fp == NULL) {
        printf("[WARN] CSVが見つかりません: %s\n", filename);
        return;
    }
    if (fgets(line, sizeof(line), fp) == NULL) {
        fclose(fp);
        return;
    }
    while (fgets(line, sizeof(line), fp) != NULL) {
        char* p = line;
        int col = 0;
        line[strcspn(line, "\r\n")] = '\0';
        while (*p != '\0') {
            char field[256];
            size_t fi = 0;
            if (*p == '"') {
                p++;
                while (*p != '\0' && *p != '"') {
                    if (fi + 1 < sizeof(field)) field[fi++] = *p;
                    p++;
                }
                if (*p == '"') p++;
                if (*p == ',') p++;
            } else {
                while (*p != '\0' && *p != ',') {
                    if (fi + 1 < sizeof(field)) field[fi++] = *p;
                    p++;
                }
                if (*p == ',') p++;
            }
            field[fi] = '\0';
            if (col == target_col) {
                if (field[0] != '\0') {
                    count += queue_item(job_fp, "ナレーション", field, skipped, queued);
                }
                break;
            }
            col++;
        }
    }
    fclose(fp);
    printf("[INFO] CSV読込: %s (新規キュー=%d件)\n", filename, count);
}

/* =========================================================================
 * 2. quest.json からセリフ・討伐対象名を抽出
 * ========================================================================= */
static void json_unescape(const char* src, char* dst, size_t dst_size) {
    size_t si = 0, di = 0;
    while (src[si] != '\0' && di + 1 < dst_size) {
        if (src[si] == '\\' && src[si + 1] != '\0') {
            si++;
            switch (src[si]) {
            case 'n': dst[di++] = '\n'; break;
            case 'r': dst[di++] = '\r'; break;
            case 't': dst[di++] = '\t'; break;
            case '"': dst[di++] = '"'; break;
            case '\\': dst[di++] = '\\'; break;
            default: dst[di++] = src[si]; break;
            }
            si++;
        } else {
            dst[di++] = src[si++];
        }
    }
    dst[di] = '\0';
}

static void collect_from_quest_json(FILE* job_fp, const char* filename, int* skipped, int* queued) {
    FILE* fp = fopen(filename, "rb");
    char* buf;
    long sz;
    const char* p;
    int before_q = *queued;

    if (fp == NULL) {
        printf("[WARN] %s が見つかりません\n", filename);
        return;
    }
    fseek(fp, 0, SEEK_END);
    sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (sz <= 0) {
        fclose(fp);
        return;
    }
    buf = (char*)malloc((size_t)sz + 1);
    if (buf == NULL) {
        fclose(fp);
        return;
    }
    fread(buf, 1, (size_t)sz, fp);
    buf[sz] = '\0';
    fclose(fp);

    /* "script" 配列内の各行を抽出 */
    p = buf;
    while ((p = strstr(p, "\"script\"")) != NULL) {
        const char* arr_start = strchr(p, '[');
        const char* arr_end = arr_start ? strchr(arr_start, ']') : NULL;
        if (!arr_start || !arr_end) break;
        p = arr_start + 1;
        while (p < arr_end) {
            char raw[1024], line[1024];
            size_t len = 0;
            while (p < arr_end && *p != '"') p++;
            if (p >= arr_end) break;
            p++;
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
                    if (len + 1 < sizeof(raw)) raw[len++] = *p;
                    p++;
                }
            }
            raw[len] = '\0';
            json_unescape(raw, line, sizeof(line));

            const char* s = line;
            while (*s == ' ' || *s == '\t') s++;

            if (strncmp(s, "ECHO ", 5) == 0) {
                queue_text_split_placeholders(job_fp, "ナレーション", s + 5, skipped, queued);
            } else if (strncmp(s, "VOICE ", 6) == 0) {
                char voice[64];
                const char* args = s + 6;
                size_t vi = 0;
                while (*args == ' ' || *args == '\t') args++;
                while (*args != '\0' && *args != ' ' && *args != '\t') {
                    if (vi + 1 < sizeof(voice)) voice[vi++] = *args;
                    args++;
                }
                voice[vi] = '\0';
                while (*args == ' ' || *args == '\t') args++;
                queue_text_split_placeholders(job_fp, voice, args, skipped, queued);
            } else if (strncmp(s, "VOICE_PARTS ", 12) == 0) {
                char voice[64], copy[1024];
                const char* args = s + 12;
                size_t vi = 0;
                char* cur;
                while (*args == ' ' || *args == '\t') args++;
                while (*args != '\0' && *args != ' ' && *args != '\t') {
                    if (vi + 1 < sizeof(voice)) voice[vi++] = *args;
                    args++;
                }
                voice[vi] = '\0';
                while (*args == ' ' || *args == '\t') args++;
                snprintf(copy, sizeof(copy), "%s", args);
                cur = copy;
                while (cur != NULL) {
                    char* sep = strchr(cur, '|');
                    if (sep) *sep = '\0';
                    queue_text_split_placeholders(job_fp, voice, cur, skipped, queued);
                    cur = sep ? (sep + 1) : NULL;
                }
            } else if (strncmp(s, "ASK_ACCEPT ", 11) == 0) {
                char copy[1024];
                char* sep;
                snprintf(copy, sizeof(copy), "%s", s + 11);
                sep = strchr(copy, '|');
                if (sep) {
                    *sep = '\0';
                    sep++;
                    while (*sep == ' ') sep++;
                    queue_text_split_placeholders(job_fp, "ナレーション", sep, skipped, queued);
                }
                queue_text_split_placeholders(job_fp, "ナレーション", copy, skipped, queued);
            }
        }
        p = arr_end + 1;
    }

    free(buf);
    printf("[INFO] JSON読込: %s (新規キュー=%d件)\n", filename, *queued - before_q);
}

/* =========================================================================
 * 3. Cソースファイル (story.c, battle.c, sys.c) から echof系リテラルを抽出
 * ========================================================================= */
static const char* read_c_string_literal(const char* p, char* out, size_t out_size) {
    char raw[1024];
    size_t len = 0;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p != '"') return NULL;
    p++;
    while (*p != '\0') {
        if (*p == '\\' && *(p + 1) != '\0') {
            if (len + 2 < sizeof(raw)) {
                raw[len++] = *p;
                raw[len++] = *(p + 1);
            }
            p += 2;
        } else if (*p == '"') {
            p++;
            /* 隣接文字列リテラルの連結に対応 */
            while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
            if (*p == '"') {
                p++;
                continue;
            }
            break;
        } else {
            if (len + 1 < sizeof(raw)) raw[len++] = *p;
            p++;
        }
    }
    raw[len] = '\0';
    json_unescape(raw, out, out_size);
    return p;
}

static void collect_from_c_source(FILE* job_fp, const char* filename, int* skipped, int* queued) {
    FILE* fp = fopen(filename, "rb");
    char* buf;
    long sz;
    const char* p;
    int before_q = *queued;

    if (fp == NULL) {
        printf("[WARN] ソースが見つかりません: %s\n", filename);
        return;
    }
    fseek(fp, 0, SEEK_END);
    sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (sz <= 0) {
        fclose(fp);
        return;
    }
    buf = (char*)malloc((size_t)sz + 1);
    if (buf == NULL) {
        fclose(fp);
        return;
    }
    fread(buf, 1, (size_t)sz, fp);
    buf[sz] = '\0';
    fclose(fp);

    p = buf;
    while (*p != '\0') {
        int is_voice = 0, is_parts = 0, is_echo = 0;
        if (strncmp(p, "echof_voice_parts(", 18) == 0) {
            is_parts = 1;
            p += 18;
        } else if (strncmp(p, "echof_voice(", 12) == 0) {
            is_voice = 1;
            p += 12;
        } else if (strncmp(p, "echof(", 6) == 0) {
            is_echo = 1;
            p += 6;
        } else if (strncmp(p, "echof_skip(", 11) == 0) {
            is_echo = 1;
            p += 11;
        } else {
            p++;
            continue;
        }

        char voice[64] = "ナレーション";
        char text[1024];

        if (is_voice || is_parts) {
            const char* next = read_c_string_literal(p, voice, sizeof(voice));
            if (next == NULL) continue;
            p = next;
        }

        /* 呼び出しの閉じ括弧 ')' までに出現する文字列リテラルをすべて登録 */
        while (*p != '\0' && *p != ')') {
            if (*p == '"') {
                const char* next = read_c_string_literal(p, text, sizeof(text));
                if (next == NULL) break;
                /* printf書式文字列 (%s, %d 等) は簡易スキップ */
                if (strchr(text, '%') == NULL) {
                    queue_item(job_fp, voice, text, skipped, queued);
                }
                p = next;
            } else {
                p++;
            }
        }
    }

    free(buf);
    printf("[INFO] ソース読込: %s (新規キュー=%d件)\n", filename, *queued - before_q);
}

int main(void) {
    HANDLE engine_proc = NULL;
    FILE* job_fp;
    FILE* ps_fp;
    int skipped = 0, queued = 0;
    int num;
    char num_buf[32];

    SetConsoleCP(932);
    SetConsoleOutputCP(932);
    CreateDirectoryA("aivis_cache", NULL);

    if (!ensure_aivis_engine_running(&engine_proc)) {
        return 1;
    }

    job_fp = fopen("aivis_cache\\jobs.tsv", "wb");
    if (job_fp == NULL) {
        fprintf(stderr, "[ERROR] jobs.tsv を作成できません\n");
        return 1;
    }

    /* 1. CSVからアイテム名・武器名・敵名・技名を動的取得 */
    collect_from_csv_column(job_fp, "アイテム.csv", 3, &skipped, &queued);
    collect_from_csv_column(job_fp, "武器.csv",     3, &skipped, &queued);
    collect_from_csv_column(job_fp, "敵.csv",       1, &skipped, &queued);
    collect_from_csv_column(job_fp, "技一覧.csv",   3, &skipped, &queued);

    /* 2. quest.json からクエストのセリフを動的取得 */
    collect_from_quest_json(job_fp, "quest.json", &skipped, &queued);

    /* 3. story.c / battle.c / sys.c からストーリー・戦闘セリフを動的取得 */
    collect_from_c_source(job_fp, "story.c",  &skipped, &queued);
    collect_from_c_source(job_fp, "battle.c", &skipped, &queued);
    collect_from_c_source(job_fp, "sys.c",    &skipped, &queued);

    /* 4. よく使われる数値パーツ (0～100, 百単位, 千単位) */
    for (num = 0; num <= 100; num++) {
        snprintf(num_buf, sizeof(num_buf), "%d", num);
        queue_item(job_fp, "ナレーション", num_buf, &skipped, &queued);
    }
    for (num = 200; num <= 900; num += 100) {
        snprintf(num_buf, sizeof(num_buf), "%d", num);
        queue_item(job_fp, "ナレーション", num_buf, &skipped, &queued);
    }
    for (num = 1000; num <= 10000; num += 1000) {
        snprintf(num_buf, sizeof(num_buf), "%d", num);
        queue_item(job_fp, "ナレーション", num_buf, &skipped, &queued);
    }
    fclose(job_fp);

    printf("[INFO] ジョブ作成完了: 新規生成対象=%d件, 既存スキップ=%d件\n", queued, skipped);

    if (queued > 0) {
        ps_fp = fopen("aivis_cache\\batch_gen.ps1", "wb");
        if (ps_fp == NULL) {
            fprintf(stderr, "[ERROR] batch_gen.ps1 を作成できません\n");
            return 1;
        }
        fprintf(ps_fp,
            "$lines = [System.IO.File]::ReadAllLines('aivis_cache\\jobs.tsv', [System.Text.Encoding]::UTF8)\n"
            "$pool = [runspacefactory]::CreateRunspacePool(1, 4)\n"
            "$pool.Open()\n"
            "$jobs = @()\n"
            "$sb = {\n"
            "  param($line)\n"
            "  if ([string]::IsNullOrWhiteSpace($line)) { return 'SKIP' }\n"
            "  $p = $line -split \"`t\", 7\n"
            "  if ($p.Length -lt 7) { return 'FAIL' }\n"
            "  $sp = [int]$p[0]; $spd = [double]$p[1]; $pit = [double]$p[2]; $intn = [double]$p[3]; $vol = [double]$p[4]\n"
            "  $out = $p[5]; $txt = $p[6]\n"
            "  try {\n"
            "    $wc = New-Object System.Net.WebClient\n"
            "    $wc.Encoding = [System.Text.Encoding]::UTF8\n"
            "    $et = [System.Uri]::EscapeDataString($txt)\n"
            "    $json = $wc.UploadString('http://127.0.0.1:10101/audio_query?speaker=' + $sp + '&text=' + $et, 'POST', '')\n"
            "    $q = $json | ConvertFrom-Json\n"
            "    $q.speedScale = $spd; $q.pitchScale = $pit; $q.intonationScale = $intn; $q.volumeScale = $vol\n"
            "    $body = $q | ConvertTo-Json -Depth 10 -Compress\n"
            "    $wc.Headers['Content-Type'] = 'application/json; charset=utf-8'\n"
            "    $wav = $wc.UploadData('http://127.0.0.1:10101/synthesis?speaker=' + $sp, 'POST', [System.Text.Encoding]::UTF8.GetBytes($body))\n"
            "    [System.IO.File]::WriteAllBytes($out, $wav)\n"
            "    return 'OK'\n"
            "  } catch {\n"
            "    return 'FAIL'\n"
            "  }\n"
            "}\n"
            "foreach ($ln in $lines) {\n"
            "  $ps = [powershell]::Create()\n"
            "  $ps.RunspacePool = $pool\n"
            "  [void]$ps.AddScript($sb).AddArgument($ln)\n"
            "  $jobs += [pscustomobject]@{ PS = $ps; Handle = $ps.BeginInvoke() }\n"
            "}\n"
            "$ok = 0; $fail = 0\n"
            "foreach ($j in $jobs) {\n"
            "  $res = $j.PS.EndInvoke($j.Handle)\n"
            "  $j.PS.Dispose()\n"
            "  if ($res -eq 'OK') { $ok++ } elseif ($res -eq 'FAIL') { $fail++ }\n"
            "  if ((($ok + $fail) %% 20) -eq 0 -or ($ok + $fail) -eq $jobs.Count) {\n"
            "    Write-Host \"[PROGRESS] $($ok + $fail) / $($jobs.Count) (OK=$ok, FAIL=$fail)\"\n"
            "  }\n"
            "}\n"
            "$pool.Close(); $pool.Dispose()\n"
            "Write-Host \"=== 完了: OK=$ok, FAIL=$fail ===\"\n"
        );
        fclose(ps_fp);

        printf("[INFO] 単一PowerShellプロセス（4並列）で一括生成を開始します...\n");
        system("powershell -NoProfile -ExecutionPolicy Bypass -File aivis_cache\\batch_gen.ps1");
    } else {
        printf("[INFO] 新規生成対象はありません。\n");
    }

    if (engine_proc != NULL) {
        TerminateProcess(engine_proc, 0);
        CloseHandle(engine_proc);
    }
    return 0;
}