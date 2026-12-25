#define _CRT_SECURE_NO_WARNINGS
#include <direct.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <windows.h>
#include <winhttp.h>
#include <mmsystem.h>

#define AIVIS_HOST L"127.0.0.1"
#define AIVIS_PORT 10101
#define CACHE_DIR "aivis_cache"

#define ENGINE_DIR_REL "AivisSpeech-Engine"
#define ENGINE_EXE_REL "AivisSpeech-Engine\\run.exe"
#define PORTABLE_ASSET_REL "AivisSpeech-Engine\\asset"

/* 全5モデル・全スタイルID */
/* 1. まお */
#define STYLE_MAO_NORMAL        888753760
#define STYLE_MAO_FUTSUU        888753761
#define STYLE_MAO_AMAAMA        888753762
#define STYLE_MAO_OCHITSUKI     888753763
#define STYLE_MAO_KARAKAI       888753764
#define STYLE_MAO_SETSUNAME     888753765

/* 2. ろてじん（長老ボイス） */
#define STYLE_ROTEJIN_NORMAL    391794336

/* 3. コハク */
#define STYLE_KOHAKU_NORMAL     1878365376
#define STYLE_KOHAKU_AMAAMA     1878365377
#define STYLE_KOHAKU_SETSUNAME  1878365378
#define STYLE_KOHAKU_NEMUTAI    1878365379

/* 4. 花音 */
#define STYLE_KANON_NORMAL      1325133120

/* 5. 阿井田 茂 */
#define STYLE_AIDA_NORMAL       1310138976
#define STYLE_AIDA_CALM         1310138977
#define STYLE_AIDA_FAR          1310138978
#define STYLE_AIDA_HEAVY        1310138979
#define STYLE_AIDA_MID          1310138980
#define STYLE_AIDA_SHOUT        1310138981
#define STYLE_AIDA_SURPRISE     1310138982

typedef struct {
    const char* model_name;
    const char* style_name;
    const char* vibe;
    int speaker_id;
    double speed_scale;
    double pitch_scale;
    double intonation_scale;
    double volume_scale;
} ModelVoice;

typedef struct {
    HINTERNET hSession;
    HINTERNET hConnect;
} AivisClient;

typedef struct {
    char name[64];
    ModelVoice voice;
} NamedVoice;

static HANDLE g_engine_process = NULL;
static char g_dst_appdata_dir[MAX_PATH] = { 0 };
static AivisClient* g_active_aivis_client = NULL;
static const ModelVoice* g_voice_catalog = NULL;
static size_t g_voice_catalog_count = 0;
static NamedVoice g_named_voices[32];
static size_t g_named_voice_count = 0;
static int g_cleanup_done = 0;

static int run_cmd_wait(const char* cmd) {
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si));
    ZeroMemory(&pi, sizeof(pi));
    si.cb = sizeof(si);

    char* mutable_cmd = _strdup(cmd);
    if (!mutable_cmd) return -1;

    BOOL ok = CreateProcessA(
        NULL, mutable_cmd, NULL, NULL, FALSE,
        CREATE_NO_WINDOW, NULL, NULL, &si, &pi
    );
    free(mutable_cmd);

    if (!ok) return -1;

    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD exit_code = 1;
    GetExitCodeProcess(pi.hProcess, &exit_code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return (int)exit_code;
}

static int get_appdata_engine_dir(char* out_dir, size_t out_size) {
    char appdata[MAX_PATH];
    DWORD len = GetEnvironmentVariableA("APPDATA", appdata, sizeof(appdata));
    if (len == 0 || len >= sizeof(appdata)) return -1;
    snprintf(out_dir, out_size, "%s\\AivisSpeech-Engine", appdata);
    return 0;
}

static int file_exists(const char* path) {
    DWORD attr = GetFileAttributesA(path);
    return (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY));
}

static int dir_exists(const char* path) {
    DWORD attr = GetFileAttributesA(path);
    return (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY));
}

static int deploy_portable_asset(const char* src_asset, const char* dst_dir) {
    if (!dir_exists(src_asset)) {
        fprintf(stderr, "[ERROR] asset フォルダが見つかりません: %s\n", src_asset);
        return -1;
    }

    if (dir_exists(dst_dir)) {
        char rm_cmd[MAX_PATH * 2];
        snprintf(rm_cmd, sizeof(rm_cmd), "cmd.exe /c rmdir /s /q \"%s\"", dst_dir);
        run_cmd_wait(rm_cmd);
    }

    char mkdir_cmd[MAX_PATH * 2];
    snprintf(mkdir_cmd, sizeof(mkdir_cmd), "cmd.exe /c mkdir \"%s\"", dst_dir);
    if (run_cmd_wait(mkdir_cmd) != 0) {
        fprintf(stderr, "[ERROR] コピー先フォルダの作成に失敗しました: %s\n", dst_dir);
        return -1;
    }

    char copy_cmd[MAX_PATH * 3];
    snprintf(copy_cmd, sizeof(copy_cmd),
        "robocopy \"%s\" \"%s\" /E /NFL /NDL /NJH /NJS /NC /NS",
        src_asset, dst_dir);
    int rc = run_cmd_wait(copy_cmd);
    if (rc >= 8) {
        fprintf(stderr, "[ERROR] robocopy 失敗 (code=%d)\n", rc);
        return -1;
    }
    return 0;
}

static int start_aivis_engine(const char* exe_path, const char* work_dir, HANDLE* out_proc) {
    *out_proc = NULL;
    if (!file_exists(exe_path)) {
        fprintf(stderr, "[ERROR] run.exe が見つかりません: %s\n", exe_path);
        return -1;
    }

    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si));
    ZeroMemory(&pi, sizeof(pi));
    si.cb = sizeof(si);

    char cmd[MAX_PATH * 2];
    snprintf(cmd, sizeof(cmd), "\"%s\"", exe_path);

    BOOL ok = CreateProcessA(
        NULL, cmd, NULL, NULL, FALSE,
        CREATE_NEW_PROCESS_GROUP, NULL, work_dir, &si, &pi
    );
    if (!ok) {
        fprintf(stderr, "[ERROR] run.exe の起動に失敗しました (GetLastError=%lu)\n", GetLastError());
        return -1;
    }

    CloseHandle(pi.hThread);
    *out_proc = pi.hProcess;
    return 0;
}

static int wait_for_engine_ready(DWORD timeout_ms) {
    DWORD start = GetTickCount();
    HINTERNET hSession = WinHttpOpen(L"AivisHealthCheck/1.0",
        WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) return -1;

    WinHttpSetTimeouts(hSession, 1000, 1000, 1500, 1500);
    HINTERNET hConnect = WinHttpConnect(hSession, AIVIS_HOST, AIVIS_PORT, 0);
    if (!hConnect) {
        WinHttpCloseHandle(hSession);
        return -1;
    }

    int ready = 0;
    while (GetTickCount() - start < timeout_ms) {
        HINTERNET hReq = WinHttpOpenRequest(hConnect, L"GET", L"/version", NULL,
            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0);
        if (hReq) {
            if (WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                WinHttpReceiveResponse(hReq, NULL)) {
                DWORD status = 0;
                DWORD status_size = sizeof(status);
                if (WinHttpQueryHeaders(hReq,
                    WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                    WINHTTP_HEADER_NAME_BY_INDEX,
                    &status, &status_size, WINHTTP_NO_HEADER_INDEX) &&
                    status == 200) {
                    ready = 1;
                }
            }
            WinHttpCloseHandle(hReq);
        }
        if (ready) break;
        Sleep(300);
    }

    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return ready ? 0 : -1;
}

static void cleanup_portable_engine(void) {
    if (g_cleanup_done) return;
    g_cleanup_done = 1;

    printf("\n[INFO] 終了処理中: エンジン停止と一時データ削除...\n");

    if (g_engine_process) {
        TerminateProcess(g_engine_process, 0);
        WaitForSingleObject(g_engine_process, 5000);
        CloseHandle(g_engine_process);
        g_engine_process = NULL;
    }

    run_cmd_wait("taskkill /IM run.exe /F >nul 2>&1");
    Sleep(200);

    if (g_dst_appdata_dir[0] != '\0' && dir_exists(g_dst_appdata_dir)) {
        char rm_cmd[MAX_PATH * 2];
        snprintf(rm_cmd, sizeof(rm_cmd), "cmd.exe /c rmdir /s /q \"%s\"", g_dst_appdata_dir);
        run_cmd_wait(rm_cmd);
        if (dir_exists(g_dst_appdata_dir)) {
            printf("[WARN] 一部ファイルが使用中のため削除しきれないものがありました: %s\n", g_dst_appdata_dir);
        }
        else {
            printf("[INFO] 削除完了: %s\n", g_dst_appdata_dir);
        }
    }
}

static BOOL WINAPI console_ctrl_handler(DWORD ctrl_type) {
    switch (ctrl_type) {
    case CTRL_C_EVENT:
    case CTRL_BREAK_EVENT:
    case CTRL_CLOSE_EVENT:
    case CTRL_LOGOFF_EVENT:
    case CTRL_SHUTDOWN_EVENT:
        cleanup_portable_engine();
        return FALSE;
    default:
        return FALSE;
    }
}

static unsigned long long fnv1a_64(const char* data, size_t len) {
    unsigned long long h = 14695981039346656037ULL;
    for (size_t i = 0; i < len; i++) {
        h ^= (unsigned char)data[i];
        h *= 1099511628211ULL;
    }
    return h;
}

static void url_encode_utf8(const char* src, char* dst, size_t dst_size) {
    static const char hex[] = "0123456789ABCDEF";
    size_t pos = 0;

    for (size_t i = 0; src[i] != '\0' && pos + 4 < dst_size; i++) {
        unsigned char c = (unsigned char)src[i];
        if ((c >= 'A' && c <= 'Z') ||
            (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            dst[pos++] = (char)c;
        }
        else {
            dst[pos++] = '%';
            dst[pos++] = hex[(c >> 4) & 0x0F];
            dst[pos++] = hex[c & 0x0F];
        }
    }
    dst[pos] = '\0';
}

static int cp932_to_utf8(const char* src, char* dst, size_t dst_size) {
    int wlen = MultiByteToWideChar(932, 0, src, -1, NULL, 0);
    if (wlen <= 0) return -1;

    wchar_t* wstr = (wchar_t*)malloc((size_t)wlen * sizeof(wchar_t));
    if (!wstr) return -1;
    MultiByteToWideChar(932, 0, src, -1, wstr, wlen);

    int u8len = WideCharToMultiByte(CP_UTF8, 0, wstr, -1, dst, (int)dst_size, NULL, NULL);
    free(wstr);
    return (u8len > 0) ? 0 : -1;
}

static int aivis_client_init(AivisClient* client) {
    client->hSession = WinHttpOpen(L"AivisDistinctVoices/1.0",
        WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS, 0);
    if (!client->hSession) return -1;

    WinHttpSetTimeouts(client->hSession, 2000, 3000, 5000, 15000);

    client->hConnect = WinHttpConnect(client->hSession, AIVIS_HOST, AIVIS_PORT, 0);
    if (!client->hConnect) {
        WinHttpCloseHandle(client->hSession);
        client->hSession = NULL;
        return -1;
    }
    return 0;
}

static void aivis_client_close(AivisClient* client) {
    if (client->hConnect) {
        WinHttpCloseHandle(client->hConnect);
        client->hConnect = NULL;
    }
    if (client->hSession) {
        WinHttpCloseHandle(client->hSession);
        client->hSession = NULL;
    }
}

static int aivis_post_raw(
    AivisClient* client,
    LPCWSTR path,
    const char* body,
    size_t body_len,
    LPCWSTR content_type,
    unsigned char** out_data,
    size_t* out_size
) {
    HINTERNET hRequest = NULL;
    unsigned char* buffer = NULL;
    size_t total_size = 0;
    int ok = -1;

    *out_data = NULL;
    *out_size = 0;

    if (!client || !client->hConnect) return -1;

    hRequest = WinHttpOpenRequest(client->hConnect, L"POST", path, NULL,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0);
    if (!hRequest) return -1;

    if (content_type != NULL) {
        WCHAR hdr[256];
        swprintf(hdr, 256, L"Content-Type: %ls", content_type);
        WinHttpAddRequestHeaders(hRequest, hdr, (DWORD)-1L, WINHTTP_ADDREQ_FLAG_ADD);
    }

    if (!WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
        (LPVOID)body, (DWORD)body_len, (DWORD)body_len, 0)) {
        goto cleanup;
    }

    if (!WinHttpReceiveResponse(hRequest, NULL)) {
        goto cleanup;
    }

    for (;;) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(hRequest, &avail)) goto cleanup;
        if (avail == 0) break;

        unsigned char* next_buf = (unsigned char*)realloc(buffer, total_size + avail + 1);
        if (!next_buf) goto cleanup;
        buffer = next_buf;

        DWORD read_bytes = 0;
        if (!WinHttpReadData(hRequest, buffer + total_size, avail, &read_bytes)) goto cleanup;
        total_size += read_bytes;
    }

    if (buffer) {
        buffer[total_size] = '\0';
    }
    *out_data = buffer;
    *out_size = total_size;
    ok = 0;

cleanup:
    if (ok != 0 && buffer) free(buffer);
    if (hRequest) WinHttpCloseHandle(hRequest);
    return ok;
}

static void set_json_number_field(char* json, size_t json_size, const char* key, double value) {
    char pattern[128];
    snprintf(pattern, sizeof(pattern), "\"%s\":", key);

    char* p = strstr(json, pattern);
    if (!p) return;

    p += strlen(pattern);
    while (*p == ' ' || *p == '\t') p++;

    char* end = p;
    while ((*end >= '0' && *end <= '9') || *end == '-' || *end == '+' || *end == '.') {
        end++;
    }

    char replacement[64];
    snprintf(replacement, sizeof(replacement), "%.3f", value);

    size_t tail_len = strlen(end);
    size_t rep_len = strlen(replacement);
    size_t prefix_len = (size_t)(p - json);

    if (prefix_len + rep_len + tail_len + 1 >= json_size) return;

    memmove(p + rep_len, end, tail_len + 1);
    memcpy(p, replacement, rep_len);
}

static void build_cache_path(const char* utf8_text, const ModelVoice* mv, char* out_path, size_t size) {
    char sig[2048];
    snprintf(sig, sizeof(sig), "%d|%.3f|%.3f|%.3f|%.3f|%s",
        mv->speaker_id, mv->speed_scale, mv->pitch_scale,
        mv->intonation_scale, mv->volume_scale, utf8_text);
    unsigned long long hash = fnv1a_64(sig, strlen(sig));
    snprintf(out_path, size, "%s\\%016llX.wav", CACHE_DIR, hash);
}

static int synthesize_cached_wav(
    AivisClient* client,
    const char* text_cp932,
    const ModelVoice* mv,
    char* out_wav_path,
    size_t wav_path_size,
    int* out_from_cache
) {
    char utf8_text[1024];
    char encoded_text[3072];
    WCHAR query_path[4096];
    WCHAR synth_path[128];
    unsigned char* query_json = NULL;
    size_t query_len = 0;
    unsigned char* wav_data = NULL;
    size_t wav_len = 0;

    if (out_from_cache) *out_from_cache = 0;

    if (cp932_to_utf8(text_cp932, utf8_text, sizeof(utf8_text)) != 0) {
        fprintf(stderr, "UTF-8変換に失敗しました\n");
        return -1;
    }

    build_cache_path(utf8_text, mv, out_wav_path, wav_path_size);
    if (file_exists(out_wav_path)) {
        if (out_from_cache) *out_from_cache = 1;
        return 0;
    }

    url_encode_utf8(utf8_text, encoded_text, sizeof(encoded_text));

    swprintf(query_path, 4096, L"/audio_query?text=%hs&speaker=%d", encoded_text, mv->speaker_id);
    if (aivis_post_raw(client, query_path, "", 0, NULL, &query_json, &query_len) != 0 || !query_json) {
        fprintf(stderr, "[%s - %s] /audio_query に失敗しました\n", mv->model_name, mv->style_name);
        return -1;
    }

    size_t adj_cap = query_len + 256;
    char* adj_json = (char*)malloc(adj_cap);
    if (!adj_json) {
        free(query_json);
        return -1;
    }
    memcpy(adj_json, query_json, query_len + 1);
    free(query_json);

    set_json_number_field(adj_json, adj_cap, "speedScale", mv->speed_scale);
    set_json_number_field(adj_json, adj_cap, "pitchScale", mv->pitch_scale);
    set_json_number_field(adj_json, adj_cap, "intonationScale", mv->intonation_scale);
    set_json_number_field(adj_json, adj_cap, "volumeScale", mv->volume_scale);

    swprintf(synth_path, 128, L"/synthesis?speaker=%d", mv->speaker_id);
    if (aivis_post_raw(client, synth_path, adj_json, strlen(adj_json),
        L"application/json", &wav_data, &wav_len) != 0 ||
        !wav_data || wav_len == 0) {
        fprintf(stderr, "[%s - %s] /synthesis に失敗しました\n", mv->model_name, mv->style_name);
        free(adj_json);
        return -1;
    }
    free(adj_json);

    FILE* fp = fopen(out_wav_path, "wb");
    if (!fp) {
        fprintf(stderr, "キャッシュ保存失敗: %s\n", out_wav_path);
        free(wav_data);
        return -1;
    }
    fwrite(wav_data, 1, wav_len, fp);
    fclose(fp);
    free(wav_data);

    return 0;
}

static NamedVoice* find_named_voice(const char* name) {
    size_t i;
    for (i = 0; i < g_named_voice_count; i++) {
        if (strcmp(g_named_voices[i].name, name) == 0) {
            return &g_named_voices[i];
        }
    }
    return NULL;
}

void register_named_voice(const char* name, const char* model_name, const char* style_name) {
    const ModelVoice* matched_voice = NULL;
    NamedVoice* named_voice;
    size_t i;

    if (name == NULL || model_name == NULL || style_name == NULL) {
        fprintf(stderr, "[ERROR] voice registration received a null argument\n");
        return;
    }

    for (i = 0; i < g_voice_catalog_count; i++) {
        if (strcmp(g_voice_catalog[i].model_name, model_name) == 0 &&
            strcmp(g_voice_catalog[i].style_name, style_name) == 0) {
            matched_voice = &g_voice_catalog[i];
            break;
        }
    }

    if (matched_voice == NULL) {
        fprintf(stderr, "[ERROR] voice preset not found: %s / %s\n", model_name, style_name);
        return;
    }

    named_voice = find_named_voice(name);
    if (named_voice == NULL) {
        if (g_named_voice_count >= sizeof(g_named_voices) / sizeof(g_named_voices[0])) {
            fprintf(stderr, "[ERROR] named voice registry is full\n");
            return;
        }
        named_voice = &g_named_voices[g_named_voice_count++];
    }

    snprintf(named_voice->name, sizeof(named_voice->name), "%s", name);
    named_voice->voice = *matched_voice;
}

void echof_voice(const char* voice_name, const char* format, ...) {
    NamedVoice* named_voice;
    char text[2048];
    char wav_path[MAX_PATH];
    va_list args;

    if (voice_name == NULL || format == NULL) {
        fprintf(stderr, "[ERROR] echof_voice received a null argument\n");
        return;
    }

    named_voice = find_named_voice(voice_name);
    if (named_voice == NULL) {
        fprintf(stderr, "[ERROR] named voice not found: %s\n", voice_name);
        return;
    }
    if (g_active_aivis_client == NULL) {
        fprintf(stderr, "[ERROR] Aivis engine is not initialized\n");
        return;
    }

    va_start(args, format);
    vsnprintf(text, sizeof(text), format, args);
    va_end(args);

    if (synthesize_cached_wav(g_active_aivis_client, text, &named_voice->voice,
        wav_path, sizeof(wav_path), NULL) != 0) {
        fprintf(stderr, "[ERROR] failed to synthesize voice: %s\n", voice_name);
        return;
    }

    printf("[%s / %s] %s", named_voice->voice.model_name,
        named_voice->voice.style_name, text);
    PlaySoundA(wav_path, NULL, SND_FILENAME | SND_SYNC);
    DeleteFileA(wav_path);
}

static void trim_newline(char* s) {
    s[strcspn(s, "\r\n")] = '\0';
}

static void speak_all_models(
    AivisClient* client,
    const char* text,
    const ModelVoice* list,
    size_t count,
    DWORD pause_ms
) {
    printf("\n=== 全 %zu パターン一括再生: 「%s」 ===\n", count, text);

    for (size_t i = 0; i < count; i++) {
        const ModelVoice* mv = &list[i];
        char wav_path[MAX_PATH];
        int from_cache = 0;
        DWORD t0 = GetTickCount();

        if (synthesize_cached_wav(client, text, mv, wav_path, sizeof(wav_path), &from_cache) == 0) {
            DWORD elapsed = GetTickCount() - t0;
            printf("  [%2zu/%2zu] %-10s / %-10s (%-12s | spd:%.2f pit:%+.2f int:%.2f vol:%.2f) [%s, %lu ms]\n",
                i + 1, count, mv->model_name, mv->style_name, mv->vibe,
                mv->speed_scale, mv->pitch_scale, mv->intonation_scale, mv->volume_scale,
                from_cache ? "キャッシュ" : "新規合成", elapsed);
            PlaySoundA(wav_path, NULL, SND_FILENAME | SND_SYNC);
            if (pause_ms > 0 && i + 1 < count) {
                Sleep(pause_ms);
            }
        }
    }

    printf("=== 全モデル再生完了 ===\n\n");
}

int main(void) {
    SetConsoleCP(932);
    SetConsoleOutputCP(932);
    SetConsoleCtrlHandler(console_ctrl_handler, TRUE);
    atexit(cleanup_portable_engine);

    _mkdir(CACHE_DIR);

    if (get_appdata_engine_dir(g_dst_appdata_dir, sizeof(g_dst_appdata_dir)) != 0) {
        fprintf(stderr, "[ERROR] %%APPDATA%% の取得に失敗しました\n");
        return 1;
    }

    printf("[INFO] ポータブルデータを展開中: %s -> %s\n", PORTABLE_ASSET_REL, g_dst_appdata_dir);
    if (deploy_portable_asset(PORTABLE_ASSET_REL, g_dst_appdata_dir) != 0) {
        return 1;
    }

    printf("[INFO] AivisSpeech Engine を起動中...\n");
    if (start_aivis_engine(ENGINE_EXE_REL, ENGINE_DIR_REL, &g_engine_process) != 0) {
        return 1;
    }

    printf("[INFO] エンジンの起動完了を待機中 (127.0.0.1:%d)...\n", AIVIS_PORT);
    if (wait_for_engine_ready(30000) != 0) {
        fprintf(stderr, "[ERROR] タイムアウト内にエンジンが応答しませんでした\n");
        return 1;
    }
    printf("[INFO] エンジン起動完了！\n\n");

    AivisClient client;
    if (aivis_client_init(&client) != 0) {
        fprintf(stderr, "[ERROR] WinHTTP の初期化に失敗しました\n");
        return 1;
    }

    /* 各スタイルの個性・声の違いを際立たせた設定 */
    ModelVoice all_models[] = {
        /* まお（高音・可変幅を大きめに調整） */
        { "まお", "ノーマル", "標準元気",   STYLE_MAO_NORMAL,       1.08,  0.04, 1.15, 1.00 },
        { "まお", "ふつー",   "超早口",     STYLE_MAO_FUTSUU,       1.32,  0.08, 1.25, 1.00 },
        { "まお", "あまあま", "甘やかし高音", STYLE_MAO_AMAAMA,     0.94,  0.10, 1.35, 0.95 },
        { "まお", "おちつき", "低速クール", STYLE_MAO_OCHITSUKI,    0.82, -0.09, 0.65, 0.90 },
        { "まお", "からかい", "小悪魔挑発", STYLE_MAO_KARAKAI,      1.18,  0.07, 1.40, 1.00 },
        { "まお", "せつなめ", "悲痛・回想", STYLE_MAO_SETSUNAME,    0.85, -0.06, 0.90, 0.85 },

        /* ろてじん（長老ボイス：重低音・ゆっくり） */
        { "ろてじん", "ノーマル", "大長老の威厳", STYLE_ROTEJIN_NORMAL,   0.78, -0.10, 0.75, 1.10 },

        /* コハク（表情・眠気・幼さの差を強調） */
        { "コハク", "ノーマル", "元気相棒",   STYLE_KOHAKU_NORMAL,    1.16,  0.06, 1.25, 1.00 },
        { "コハク", "あまあま", "甘々応援",   STYLE_KOHAKU_AMAAMA,    0.96,  0.09, 1.35, 0.95 },
        { "コハク", "せつなめ", "しんみり",   STYLE_KOHAKU_SETSUNAME, 0.86, -0.05, 0.80, 0.88 },
        { "コハク", "ねむたい", "居眠り低速", STYLE_KOHAKU_NEMUTAI,   0.78, -0.10, 0.55, 0.82 },

        /* 花音（アナウンス・知的・軽快で差をつける） */
        { "花音", "ノーマル", "清楚アナウンス", STYLE_KANON_NORMAL,   1.02,  0.02, 1.05, 1.00 },

        /* 阿井田 茂（男性・低音?絶叫・無線・機械まで幅広く） */
        { "阿井田 茂", "ノーマル", "標準男性",   STYLE_AIDA_NORMAL,      1.00, -0.02, 1.00, 1.00 },
        { "阿井田 茂", "Calm",     "冷静参謀",   STYLE_AIDA_CALM,        0.90, -0.07, 0.60, 0.92 },
        { "阿井田 茂", "Far",      "遠方・無線", STYLE_AIDA_FAR,         1.06,  0.03, 0.50, 0.85 },
        { "阿井田 茂", "Heavy",    "重厚ボス",   STYLE_AIDA_HEAVY,       0.78, -0.10, 0.70, 1.15 },
        { "阿井田 茂", "Mid",      "無感情AI",   STYLE_AIDA_MID,         1.05, -0.05, 0.25, 0.95 },
        { "阿井田 茂", "Shout",    "戦闘・絶叫", STYLE_AIDA_SHOUT,       1.24,  0.08, 1.40, 1.15 },
        { "阿井田 茂", "Surprise", "驚愕・動揺", STYLE_AIDA_SURPRISE,    1.20,  0.10, 1.40, 1.08 }
    };
    size_t model_count = sizeof(all_models) / sizeof(all_models[0]);
    g_voice_catalog = all_models;
    g_voice_catalog_count = model_count;

    register_named_voice("???Y???", "???", "?m?[?}??");
    register_named_voice("??q???", "?R?n?N", "???????");
    register_named_voice("?{?X???", "????c ??", "Heavy");
    register_named_voice("?i???[?V????", "???", "?m?[?}??");

    char text_buf[512];
    printf("=== 全モデル一括再生（違い強調版） ===\n");
    printf("言葉を入力すると、全 %zu パターンで順番に連続再生します。\n", model_count);
    printf("空行 または quit で終了します。\n\n");

    for (;;) {
        printf("言葉を入力してください: ");
        if (!fgets(text_buf, sizeof(text_buf), stdin)) break;
        trim_newline(text_buf);

        if (text_buf[0] == '\0' || _stricmp(text_buf, "quit") == 0) break;

        speak_all_models(&client, text_buf, all_models, model_count, 250);
    }

    aivis_client_close(&client);
    g_active_aivis_client = NULL;
    cleanup_portable_engine();
    return 0;
}