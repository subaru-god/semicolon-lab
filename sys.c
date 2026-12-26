#include "header.h"

/* save.cへ以降したため確認のためコメント化
#ifdef _WIN32
#include <direct.h>
#include <io.h>
#define SAVE_DIRECTORY_SEPARATOR "\\"
#define create_save_directory(path) _mkdir(path)
#else
#include <dirent.h>
#include <sys/stat.h>
#define SAVE_DIRECTORY_SEPARATOR "/"
#define create_save_directory(path) mkdir(path, 0777)
#endif

#define SAVE_ARRAY_SIZE 1000
*/

// 合成音声を流す関数 (getchar()がある)
#ifdef _WIN32
static HANDLE echof_process = NULL;

#ifndef INVALID_FILE_ATTRIBUTES
#define INVALID_FILE_ATTRIBUTES ((DWORD)-1)
#endif

#ifndef JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE
#define JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE 0x00002000
#endif
#endif

#include <stdio.h>

/* 整数(int)を文字列に変換して返す（1回の呼び出しで16個まで安全） */
const char* v_int(int val) {
    static char bufs[16][32];
    static int idx = 0;
    char* p = bufs[idx];
    idx = (idx + 1) % 16;
    sprintf(p, "%d", val);
    return p;
}

/* 小数(double / float)を文字列に変換して返す */
const char* v_float(double val) {
    static char bufs[16][32];
    static int idx = 0;
    char* p = bufs[idx];
    idx = (idx + 1) % 16;
    sprintf(p, "%.1f", val);
    return p;
}

void wait_for_input_line(void) {
    int input;

    do {
        input = getchar();
    } while (input != '\n' && input != EOF);
}

static void echof_v(const char* format, va_list args, int wait_for_input) {
#ifdef _WIN32
    char text_buffer[1024];
    char clean_buffer[2048] = { 0 };
    char command_buffer[4096];
    STARTUPINFOA startup_info;
    PROCESS_INFORMATION process_info;
    DWORD process_state;
    int i, j = 0;
#endif

    if (automatic_test_mode)
        wait_for_input = 0;
#ifdef _WIN32

    // 1. フォーマット文字列の組み立て
    vsprintf(text_buffer, format, args);

    // 2. PowerShellエラーの原因となる「改行」や「シングルクォート」を除去・整形
    for (i = 0; text_buffer[i] != '\0'; i++) {
        if (text_buffer[i] == '\r' || text_buffer[i] == '\n') {
            continue; // 改行文字は音声コマンドから除外
        }
        if (text_buffer[i] == '\'') {
            clean_buffer[j++] = '\''; // シングルクォートのエスケープ
        }
        clean_buffer[j++] = text_buffer[i];
    }
    clean_buffer[j] = '\0';

    // 3. 既存のPowerShell音声再生プロセスを終了（音声の上書き）
    if (echof_process != NULL) {
        process_state = 0;
        if (GetExitCodeProcess(echof_process, &process_state) && process_state == STILL_ACTIVE) {
            TerminateProcess(echof_process, 0);
        }
        CloseHandle(echof_process);
        echof_process = NULL;
    }

    // 4. PowerShellを呼び出して読み上げ（フォールバック用 System.Speech）
    sprintf(command_buffer,
        "powershell.exe -NoProfile -ExecutionPolicy Bypass -Command "
        "\"Add-Type -AssemblyName System.Speech; "
        "$s = New-Object System.Speech.Synthesis.SpeechSynthesizer; "
        "$s.Rate = 3; $s.Volume = 100; $s.Speak('%s');\"",
        clean_buffer);

    memset(&startup_info, 0, sizeof(startup_info));
    startup_info.cb = sizeof(startup_info);
    memset(&process_info, 0, sizeof(process_info));

    if (CreateProcessA(NULL, command_buffer, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &startup_info,
        &process_info)) {
        echof_process = process_info.hProcess;
        CloseHandle(process_info.hThread);
    }
    else {
        log_error("AUDIO", "failed to start speech command: error %lu", GetLastError());
    }

    // 画面には元のテキスト（改行あり）を表示
    printf("%s", text_buffer);

    // エンターキー待機
    if (wait_for_input) {
        wait_for_input_line();
    }
#else
    vprintf(format, args);
    if (wait_for_input) {
        wait_for_input_line();
    }
#endif
}

#define ECHOF_NARRATION_VOICE "ナレーション"

static void echof_voice_ex(const char* voice_name, const char* format, va_list args, int wait_for_input,
    int trailing_newline, int wrap_voice_name);

void echof(const char* format, ...) {
    va_list args;

    if (format == NULL) {
        return;
    }

    va_start(args, format);
    echof_voice_ex(ECHOF_NARRATION_VOICE, format, args, 1, 1, 0);
    va_end(args);
}

void echof_skip(const char* format, ...) {
    va_list args;

    if (format == NULL) {
        return;
    }

    va_start(args, format);
    echof_voice_ex(ECHOF_NARRATION_VOICE, format, args, 0, 0, 0);
    va_end(args);
}

#define MAX_NAMED_VOICES 32

typedef struct {
    char name[64];
    char model_name[64];
    char style_name[64];
    double speed_scale;
    double pitch_scale;
    double intonation_scale;
    double volume_scale;
} NamedVoice;

static NamedVoice named_voices[MAX_NAMED_VOICES];
static size_t named_voice_count = 0;

static NamedVoice* find_named_voice(const char* voice_name) {
    size_t i;
    if (voice_name == NULL) {
        return NULL;
    }
    for (i = 0; i < named_voice_count; i++) {
        if (strcmp(named_voices[i].name, voice_name) == 0) {
            return &named_voices[i];
        }
    }
    return NULL;
}

void register_named_voice_ex(const char* name, const char* model_name, const char* style_name, double speed_scale,
    double pitch_scale, double intonation_scale, double volume_scale) {
    NamedVoice* voice;

    if (name == NULL || model_name == NULL || style_name == NULL) {
        log_error("AUDIO", "register_named_voice_ex received a null argument");
        return;
    }

    voice = find_named_voice(name);
    if (voice == NULL) {
        if (named_voice_count >= MAX_NAMED_VOICES) {
            log_error("AUDIO", "named voice registry is full");
            return;
        }
        voice = &named_voices[named_voice_count++];
    }

    snprintf(voice->name, sizeof(voice->name), "%s", name);
    snprintf(voice->model_name, sizeof(voice->model_name), "%s", model_name);
    snprintf(voice->style_name, sizeof(voice->style_name), "%s", style_name);
    voice->speed_scale = speed_scale;
    voice->pitch_scale = pitch_scale;
    voice->intonation_scale = intonation_scale;
    voice->volume_scale = volume_scale;
}

void register_named_voice(const char* name, const char* model_name, const char* style_name) {
    register_named_voice_ex(name, model_name, style_name, 1.0, 0.0, 1.0, 1.0);
}

static int ensure_aivis_engine_running(void);
static int aivis_engine_ready(void);

void init_story_voices(void) {
    // 人物名 音声モデル名 音声スタイル 話速 音程 抑揚 音量
    register_named_voice_ex("ナレーション", "花音", "ノーマル", 1.19, -0.06, 0.00, 1.00);
    register_named_voice_ex("勇者", "まお", "ノーマル", 1.08, 0.04, 1.15, 1.00);
    register_named_voice_ex("母", "コハク", "ノーマル", 0.96, -0.15, 0.00, 1.56);
    register_named_voice_ex("父", "澤原 玄二郎", "ノーマル", 0.78, -0.10, 0.70, 1.15);
    register_named_voice_ex("長老", "ろてじん", "ノーマル", 0.78, -0.10, 0.75, 1.10);
    register_named_voice_ex("魔王", "阿井田 茂", "Shout", 1.24, 0.08, 1.40, 1.15);
    register_named_voice_ex("ボス", "阿井田 茂", "ノーマル", 0.78, -0.10, 0.70, 1.15);
    register_named_voice_ex("村人", "コハク", "ノーマル", 1.16, 0.06, 1.25, 1.00);
    ensure_aivis_engine_running();
}

static HANDLE g_aivis_engine_proc = NULL;
static HANDLE g_aivis_job = NULL;
static int g_aivis_atexit_registered = 0;

static void cleanup_aivis_engine(void) {
    if (g_aivis_engine_proc != NULL) {
        TerminateProcess(g_aivis_engine_proc, 0);
        CloseHandle(g_aivis_engine_proc);
        g_aivis_engine_proc = NULL;
    }
    if (g_aivis_job != NULL) {
        CloseHandle(g_aivis_job);
        g_aivis_job = NULL;
    }
}

static void attach_process_to_kill_job(HANDLE proc) {
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION info;

    if (proc == NULL) {
        return;
    }
    if (g_aivis_job == NULL) {
        g_aivis_job = CreateJobObjectA(NULL, NULL);
        if (g_aivis_job == NULL) {
            fprintf(stderr, "[AUDIO] CreateJobObjectA failed (err=%lu)\n", GetLastError());
            return;
        }
        ZeroMemory(&info, sizeof(info));
        info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!SetInformationJobObject(g_aivis_job, JobObjectExtendedLimitInformation, &info, sizeof(info))) {
            fprintf(stderr, "[AUDIO] SetInformationJobObject failed (err=%lu)\n", GetLastError());
            CloseHandle(g_aivis_job);
            g_aivis_job = NULL;
            return;
        }
    }
    if (!AssignProcessToJobObject(g_aivis_job, proc)) {
        fprintf(stderr, "[AUDIO] AssignProcessToJobObject failed (err=%lu)\n", GetLastError());
    }
}

static int g_aivis_license_shown = 0;

static void print_aivis_license_notice(void) {
    if (g_aivis_license_shown) {
        return;
    }
    g_aivis_license_shown = 1;
    cls();
    printf("このゲームはAivisSpeech-EngineおよびAivisHubのモデルを使用しております。\n");
    printf("ライセンス詳細は添付のライセンス文書をご確認ください。\n");
    printf("\n\nゲーム起動中です。しばらくお待ちください...");
    fflush(stdout);
}

static int ensure_aivis_engine_running(void) {
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    char full_exe[MAX_PATH];
    char full_dir[MAX_PATH];
    char cmd_line[MAX_PATH * 2];
    DWORD start_tick;
    DWORD wait_res;
    DWORD exit_code = 0;

    print_aivis_license_notice();
    if (aivis_engine_ready()) {
        return 1;
    }

    if (g_aivis_engine_proc != NULL) {
        if (!GetExitCodeProcess(g_aivis_engine_proc, &exit_code) || exit_code != STILL_ACTIVE) {
            CloseHandle(g_aivis_engine_proc);
            g_aivis_engine_proc = NULL;
        }
    }

    if (g_aivis_engine_proc == NULL) {
        /* まず相対パスを確認し、見つからなければ固定パスへフォールバック */
        if (GetFullPathNameA("AivisSpeech-Engine\\run.exe", sizeof(full_exe), full_exe, NULL) == 0 ||
            GetFileAttributesA(full_exe) == INVALID_FILE_ATTRIBUTES) {
            snprintf(full_exe, sizeof(full_exe),
                "D:\\codes\\GitHub\\subaru-god\\semicolon-lab\\AivisSpeech-Engine\\run.exe");
            snprintf(full_dir, sizeof(full_dir),
                "D:\\codes\\GitHub\\subaru-god\\semicolon-lab\\AivisSpeech-Engine");
            if (GetFileAttributesA(full_exe) == INVALID_FILE_ATTRIBUTES) {
                fprintf(stderr, "[AUDIO] AivisSpeech-Engine\\run.exe not found: %s\n", full_exe);
                return 0;
            }
        }
        else {
            if (GetFullPathNameA("AivisSpeech-Engine", sizeof(full_dir), full_dir, NULL) == 0) {
                fprintf(stderr, "[AUDIO] Failed to resolve AivisSpeech-Engine directory\n");
                return 0;
            }
        }

        ZeroMemory(&si, sizeof(si));
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        ZeroMemory(&pi, sizeof(pi));
        snprintf(cmd_line, sizeof(cmd_line), "\"%s\"", full_exe);

        if (!CreateProcessA(full_exe, cmd_line, NULL, NULL, FALSE,
            CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP,
            NULL, full_dir, &si, &pi)) {
            fprintf(stderr, "[AUDIO] CreateProcessA failed (err=%lu)\n", GetLastError());
            return 0;
        }
        CloseHandle(pi.hThread);
        g_aivis_engine_proc = pi.hProcess;
        attach_process_to_kill_job(g_aivis_engine_proc);
        if (!g_aivis_atexit_registered) {
            atexit(cleanup_aivis_engine);
            g_aivis_atexit_registered = 1;
        }
    }

    start_tick = GetTickCount();
    while (GetTickCount() - start_tick < 180000) {
        wait_res = WaitForSingleObject(g_aivis_engine_proc, 500);
        if (wait_res == WAIT_OBJECT_0) {
            if (!GetExitCodeProcess(g_aivis_engine_proc, &exit_code)) {
                exit_code = 0;
            }
            fprintf(stderr, "[AUDIO] AivisSpeech-Engine exited unexpectedly (code=%lu)\n",
                (unsigned long)exit_code);
            CloseHandle(g_aivis_engine_proc);
            g_aivis_engine_proc = NULL;
            return 0;
        }
        if (aivis_engine_ready()) {
            return 1;
        }
    }
    fprintf(stderr, "[AUDIO] Timed out waiting for AivisSpeech-Engine (127.0.0.1:10101)\n");
    return 0;
}

static int lookup_aivis_speaker_id(const char* model_name, const char* style_name) {
    if (model_name == NULL || style_name == NULL) {
        return -1;
    }
    if (strcmp(model_name, "まお") == 0) {
        if (strcmp(style_name, "ノーマル") == 0)
            return 888753760;
        if (strcmp(style_name, "ふつー") == 0)
            return 888753761;
        if (strcmp(style_name, "あまあま") == 0)
            return 888753762;
        if (strcmp(style_name, "おちつき") == 0)
            return 888753763;
        if (strcmp(style_name, "からかい") == 0)
            return 888753764;
        if (strcmp(style_name, "せつなめ") == 0)
            return 888753765;
    }
    else if (strcmp(model_name, "ろてじん") == 0) {
        if (strcmp(style_name, "ノーマル") == 0)
            return 391794336;
    }
    else if (strcmp(model_name, "コハク") == 0) {
        if (strcmp(style_name, "ノーマル") == 0)
            return 1878365376;
        if (strcmp(style_name, "あまあま") == 0)
            return 1878365377;
        if (strcmp(style_name, "せつなめ") == 0)
            return 1878365378;
        if (strcmp(style_name, "ねむたい") == 0)
            return 1878365379;
    }
    else if (strcmp(model_name, "花音") == 0) {
        if (strcmp(style_name, "ノーマル") == 0)
            return 1325133120;
    }
    else if (strcmp(model_name, "阿井田 茂") == 0) {
        if (strcmp(style_name, "ノーマル") == 0)
            return 1310138976;
        if (strcmp(style_name, "Calm") == 0)
            return 1310138977;
        if (strcmp(style_name, "Far") == 0)
            return 1310138978;
        if (strcmp(style_name, "Heavy") == 0)
            return 1310138979;
        if (strcmp(style_name, "Mid") == 0)
            return 1310138980;
        if (strcmp(style_name, "Shout") == 0)
            return 1310138981;
        if (strcmp(style_name, "Surprise") == 0)
            return 1310138982;
    }
    return -1;
}

static int aivis_engine_ready(void) {
    int rc = system("curl.exe -s -f --max-time 2 http://127.0.0.1:10101/version >nul 2>nul");
    return rc == 0;
}

#ifdef _MSC_VER
#define KBHIT _kbhit
#define GETCH _getch
#else
#define KBHIT kbhit
#define GETCH getch
#endif

static int g_voice_interrupted = 0;

static unsigned long fnv1a_32(const char* data, size_t len) {
    unsigned long h = 2166136261UL;
    size_t i;
    for (i = 0; i < len; i++) {
        h ^= (unsigned char)data[i];
        h *= 16777619UL;
    }
    return h;
}

#ifdef _WIN32
static void erase_loading_chars(int count) {
    int i;
    if (count <= 0) {
        return;
    }
    for (i = 0; i < count; i++) {
        putchar('\b');
    }
    for (i = 0; i < count; i++) {
        putchar(' ');
    }
    for (i = 0; i < count; i++) {
        putchar('\b');
    }
    fflush(stdout);
}

static int run_cmd_with_loading_typewriter(const char* cmd, const char* log_path) {
    static const char* const loading_seq[] = {
        "\x93\xc7", /* 読 */
        "\x82\xdd", /* み */
        "\x8d\x9e", /* 込 */
        "\x82\xdd", /* み */
        "\x92\x86", /* 中 */
        ".",
        ".",
        "."
    };
    const int seq_len = (int)(sizeof(loading_seq) / sizeof(loading_seq[0]));
    char cmdline[8192];
    SECURITY_ATTRIBUTES sa;
    HANDLE hLog = INVALID_HANDLE_VALUE;
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    DWORD exit_code = 1;
    BOOL inherit_handles = FALSE;
    int step = 0;
    int printed_chars = 0;

    if (cmd == NULL) {
        return -1;
    }

    snprintf(cmdline, sizeof(cmdline), "%s", cmd);
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    ZeroMemory(&pi, sizeof(pi));

    if (log_path != NULL) {
        sa.nLength = sizeof(sa);
        sa.lpSecurityDescriptor = NULL;
        sa.bInheritHandle = TRUE;
        hLog = CreateFileA(log_path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
            &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (hLog != INVALID_HANDLE_VALUE) {
            si.dwFlags |= STARTF_USESTDHANDLES;
            si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
            si.hStdOutput = hLog;
            si.hStdError = hLog;
            inherit_handles = TRUE;
        }
    }

    if (!CreateProcessA(NULL, cmdline, NULL, NULL, inherit_handles, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
        if (hLog != INVALID_HANDLE_VALUE) {
            CloseHandle(hLog);
        }
        return system(cmd);
    }

    while (WaitForSingleObject(pi.hProcess, 80) == WAIT_TIMEOUT) {
        if (step == seq_len) {
            erase_loading_chars(printed_chars);
            printed_chars = 0;
            step = 0;
        }
        printf("%s", loading_seq[step]);
        fflush(stdout);
        printed_chars += (strlen(loading_seq[step]) >= 2 && (unsigned char)loading_seq[step][0] >= 0x80) ? 2 : 1;
        step++;
    }

    erase_loading_chars(printed_chars);

    if (!GetExitCodeProcess(pi.hProcess, &exit_code)) {
        exit_code = 1;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (hLog != INVALID_HANDLE_VALUE) {
        CloseHandle(hLog);
    }
    return (int)exit_code;
}
#endif

/* Returns min consecutive run length to strip (1 = always strip, 3 = strip 3+, 0 = keep). */
static int get_decoration_min_run(wchar_t ch) {
    switch ((unsigned int)ch) {
    case 0x300C: /* 「 */
    case 0x300D: /* 」 */
    case 0x300E: /* 『 */
    case 0x300F: /* 』 */
    case '|':
    case '_':
    case '~':
    case 0xFF5C: /* ｜ */
    case 0x2015: /* ― */
    case 0x2500: /* ─ */
    case 0x2501: /* ━ */
    case 0x301C: /* wave dash */
    case 0xFF5E: /* ～ */
    case 0x2026: /* … */
    case 0x30FB: /* ・ */
        return 1;
    case '=':
    case '-':
    case '+':
    case '*':
    case '/':
    case ',':
    case '.':
    case 0xFF1D: /* ＝ */
    case 0xFF0D: /* － */
    case 0xFF0B: /* ＋ */
    case 0xFF0A: /* ＊ */
    case 0xFF0F: /* ／ */
    case 0x3001: /* 、 */
    case 0x3002: /* 。 */
    case 0xFF0C: /* ， */
    case 0xFF0E: /* ． */
        return 3;
    default:
        return 0;
    }
}

static void strip_repeated_decorations(wchar_t* wstr) {
    size_t read_idx = 0;
    size_t write_idx = 0;
    size_t k;

    if (wstr == NULL) {
        return;
    }

    while (wstr[read_idx] != L'\0') {
        wchar_t ch = wstr[read_idx];
        size_t run_len = 1;
        int min_run;
        while (wstr[read_idx + run_len] == ch) {
            run_len++;
        }
        min_run = get_decoration_min_run(ch);
        if (min_run > 0 && run_len >= (size_t)min_run) {
            read_idx += run_len;
            continue;
        }
        for (k = 0; k < run_len; k++) {
            wstr[write_idx++] = ch;
        }
        read_idx += run_len;
    }
    wstr[write_idx] = L'\0';
}

static int prepare_aivis_wav(const NamedVoice* voice, const char* text, char* out_wav_path, size_t out_size) {
    int speaker_id;
    char clean_text[1024] = { 0 };
    char key_buf[1280] = { 0 };
    char cmd[4096] = { 0 };
    const char* txt_path = "aivis_cache\\current.txt";
    const char* log_path = "aivis_cache\\ps_err.log";
    FILE* fp;
    size_t i, j;
    int wlen;
    int u8len;
    wchar_t* wstr;
    char* u8str;
    unsigned long h;
    int rc;

    speaker_id = lookup_aivis_speaker_id(voice->model_name, voice->style_name);
    if (speaker_id < 0) {
        return -1;
    }

    j = 0;
    for (i = 0; text[i] != '\0' && j + 1 < sizeof(clean_text); i++) {
        if (text[i] == '\r' || text[i] == '\n') {
            continue;
        }
        clean_text[j++] = text[i];
    }
    clean_text[j] = '\0';
    if (clean_text[0] == '\0') {
        return 0;
    }

    CreateDirectoryA("aivis_cache", NULL);

    snprintf(key_buf, sizeof(key_buf), "%d|%.3f|%.3f|%.3f|%.3f|%s", speaker_id, voice->speed_scale, voice->pitch_scale,
        voice->intonation_scale, voice->volume_scale, clean_text);
    h = fnv1a_32(key_buf, strlen(key_buf));
    snprintf(out_wav_path, out_size, "aivis_cache\\%08lX.wav", h);

    if (GetFileAttributesA(out_wav_path) != INVALID_FILE_ATTRIBUTES) {
        return 1;
    }

    if (!ensure_aivis_engine_running()) {
        return -1;
    }

    wlen = MultiByteToWideChar(932, 0, clean_text, -1, NULL, 0);
    if (wlen <= 0) {
        return -1;
    }
    wstr = (wchar_t*)malloc((size_t)wlen * sizeof(wchar_t));
    if (wstr == NULL) {
        return -1;
    }
    MultiByteToWideChar(932, 0, clean_text, -1, wstr, wlen);
    strip_repeated_decorations(wstr);
    if (wstr[0] == L'\0') {
        free(wstr);
        return 0;
    }
    u8len = WideCharToMultiByte(CP_UTF8, 0, wstr, -1, NULL, 0, NULL, NULL);
    u8str = (char*)malloc((size_t)u8len);
    if (u8str == NULL) {
        free(wstr);
        return -1;
    }
    WideCharToMultiByte(CP_UTF8, 0, wstr, -1, u8str, u8len, NULL, NULL);
    free(wstr);

    fp = fopen(txt_path, "wb");
    if (fp == NULL) {
        free(u8str);
        return -1;
    }
    fwrite(u8str, 1, (size_t)(u8len - 1), fp);
    fclose(fp);
    free(u8str);

    /* シェルリダイレクト(>nul 2>nul)や不正なtry/catchを除去し、CreateProcessAの標準ハンドルでログ取得 */
    snprintf(cmd, sizeof(cmd),
        "powershell -NoProfile -Command \""
        "$ErrorActionPreference = 'Stop'; "
        "$wc = New-Object System.Net.WebClient; "
        "$wc.Encoding = [System.Text.Encoding]::UTF8; "
        "$t = [System.IO.File]::ReadAllText('%s', [System.Text.Encoding]::UTF8); "
        "$et = [System.Uri]::EscapeDataString($t); "
        "$json = $wc.UploadString('http://127.0.0.1:10101/audio_query?speaker=%d&text=' + $et, 'POST', ''); "
        "$q = $json | ConvertFrom-Json; "
        "$q.speedScale = %.3f; $q.pitchScale = %.3f; $q.intonationScale = %.3f; $q.volumeScale = %.3f; "
        "$body = $q | ConvertTo-Json -Depth 10 -Compress; "
        "$wc.Headers['Content-Type'] = 'application/json; charset=utf-8'; "
        "$wav = $wc.UploadData('http://127.0.0.1:10101/synthesis?speaker=%d', 'POST', "
        "[System.Text.Encoding]::UTF8.GetBytes($body)); "
        "[System.IO.File]::WriteAllBytes('%s', $wav)\"",
        txt_path, speaker_id, voice->speed_scale, voice->pitch_scale, voice->intonation_scale, voice->volume_scale,
        speaker_id, out_wav_path);

#ifdef _WIN32
    rc = run_cmd_with_loading_typewriter(cmd, log_path);
#else
    rc = system(cmd);
#endif
    if (rc != 0) {
        log_error("AUDIO", "Aivis synthesis failed (rc=%d), see %s", rc, log_path);
        return -1;
    }
    if (GetFileAttributesA(out_wav_path) == INVALID_FILE_ATTRIBUTES) {
        log_error("AUDIO", "Aivis wav not created: %s", out_wav_path);
        return -1;
    }
    return 1;
}

static void emit_one_char(const unsigned char** pp) {
    const unsigned char* p = *pp;
    if (((*p >= 0x81 && *p <= 0x9F) || (*p >= 0xE0 && *p <= 0xFC)) && p[1] != '\0') {
        putchar(*p++);
        putchar(*p++);
    }
    else {
        putchar(*p++);
    }
    *pp = p;
}

static DWORD get_wav_duration_ms(const char* wav_path) {
    FILE* fp;
    unsigned char hdr[12];
    unsigned char chdr[8];
    unsigned char fmt[16];
    unsigned long byte_rate = 0;
    unsigned long data_size = 0;
    unsigned long chunk_size;

    if (wav_path == NULL || wav_path[0] == '\0') {
        return 0;
    }
    fp = fopen(wav_path, "rb");
    if (fp == NULL) {
        return 0;
    }
    if (fread(hdr, 1, 12, fp) != 12 || memcmp(hdr, "RIFF", 4) != 0 || memcmp(hdr + 8, "WAVE", 4) != 0) {
        fclose(fp);
        return 0;
    }
    while (fread(chdr, 1, 8, fp) == 8) {
        chunk_size = (unsigned long)chdr[4]
            | ((unsigned long)chdr[5] << 8)
            | ((unsigned long)chdr[6] << 16)
            | ((unsigned long)chdr[7] << 24);
        if (memcmp(chdr, "fmt ", 4) == 0 && chunk_size >= 16) {
            if (fread(fmt, 1, 16, fp) != 16) {
                break;
            }
            byte_rate = (unsigned long)fmt[8]
                | ((unsigned long)fmt[9] << 8)
                | ((unsigned long)fmt[10] << 16)
                | ((unsigned long)fmt[11] << 24);
            if (chunk_size > 16) {
                fseek(fp, (long)(chunk_size - 16), SEEK_CUR);
            }
        }
        else if (memcmp(chdr, "data", 4) == 0) {
            data_size = chunk_size;
            break;
        }
        else {
            fseek(fp, (long)chunk_size, SEEK_CUR);
        }
        if (chunk_size & 1UL) {
            fseek(fp, 1L, SEEK_CUR);
        }
    }
    fclose(fp);
    if (byte_rate == 0 || data_size == 0) {
        return 0;
    }
    return (DWORD)(((double)data_size * 1000.0) / (double)byte_rate);
}

static void play_and_typewriter_sync(const char* text, char wav_paths[][MAX_PATH], int wav_count,
    int trailing_newline) {
    const unsigned char* p = (const unsigned char*)text;
    DWORD now;
    DWORD next_char_tick = 0;
    DWORD cur_wav_play_tick = 0;
    DWORD cur_wav_duration_ms = 0;
    int cur_wav = 0;
    int wav_playing = 0;
    int text_started = 0;
    int text_done = (p == NULL || *p == '\0');
    int skip_text = 0;
    size_t blen;

    g_voice_interrupted = 0;

    while (cur_wav < wav_count) {
        if (PlaySoundA(wav_paths[cur_wav], NULL, SND_FILENAME | SND_ASYNC)) {
            wav_playing = 1;
            cur_wav_play_tick = GetTickCount();
            cur_wav_duration_ms = get_wav_duration_ms(wav_paths[cur_wav]);
            cur_wav++;
            break;
        }
        cur_wav++;
    }

    if (!text_done) {
        text_started = 1;
        emit_one_char(&p);
        if (*p == '\0') {
            text_done = 1;
        }
        fflush(stdout);
        next_char_tick = GetTickCount() + 100;
    }

    while (!text_done || wav_playing) {
        now = GetTickCount();

        if (KBHIT()) {
            int ch = GETCH();
            if (ch == '\r' || ch == '\n') {
                if (!text_done && !skip_text) {
                    /* 1回目のEnter: テキストを最後まで一気に出し、音声はそのまま再生を続ける */
                    skip_text = 1;
                    text_started = 1;
                    g_voice_interrupted = 1;
                }
                else if (wav_playing) {
                    /* 音声再生中（全文表示後または1回目スキップ後）のEnter: 音声を止めて次へ */
                    PlaySoundA(NULL, NULL, 0);
                    wav_playing = 0;
                    g_voice_interrupted = 1;
                }
            }
        }

        if (!text_done && text_started && (skip_text || (LONG)(now - next_char_tick) >= 0)) {
            do {
                emit_one_char(&p);
                if (*p == '\0') {
                    text_done = 1;
                    break;
                }
            } while (skip_text);
            fflush(stdout);
            next_char_tick = now + 100;
        }

        if (wav_playing && (now - cur_wav_play_tick) >= (cur_wav_duration_ms > 15 ? cur_wav_duration_ms : 15)) {
            if (PlaySoundA(NULL, NULL, SND_NOSTOP) != 0) {
                wav_playing = 0;
                while (cur_wav < wav_count) {
                    if (PlaySoundA(wav_paths[cur_wav], NULL, SND_FILENAME | SND_ASYNC)) {
                        wav_playing = 1;
                        cur_wav_play_tick = GetTickCount();
                        cur_wav_duration_ms = get_wav_duration_ms(wav_paths[cur_wav]);
                        cur_wav++;
                        break;
                    }
                    cur_wav++;
                }
            }
        }

        if (!text_done || wav_playing) {
            Sleep(15);
        }
    }

    if (trailing_newline) {
        putchar('\n');
        fflush(stdout);
        if (text != NULL) {
            blen = strlen(text);
            if (blen == 0 || text[blen - 1] != '\n') {
                putchar('\n');
                fflush(stdout);
            }
        }
    }
    else {
        fflush(stdout);
    }
}

static void append_part(char parts[][256], int* count, const char* text) {
    if (text == NULL || text[0] == '\0' || *count >= 16) {
        return;
    }
    snprintf(parts[*count], 256, "%s", text);
    (*count)++;
}

static void format_voice_display_buffer(const char* voice_name, char* buffer, size_t buffer_size) {
    char content[1024];
    size_t len;
    int has_newline = 0;

    if (voice_name == NULL || voice_name[0] == '\0' || buffer == NULL || buffer_size == 0) {
        return;
    }
    if (strcmp(voice_name, ECHOF_NARRATION_VOICE) == 0) {
        return;
    }

    snprintf(content, sizeof(content), "%s", buffer);
    len = strlen(content);
    while (len > 0 && (content[len - 1] == '\n' || content[len - 1] == '\r')) {
        if (content[len - 1] == '\n') {
            has_newline = 1;
        }
        content[len - 1] = '\0';
        len--;
    }

    snprintf(buffer, buffer_size, "%s\x81\x75%s\x81\x76%s", voice_name, content, has_newline ? "\n" : "");
}

static void echof_voice_ex(const char* voice_name, const char* format, va_list args, int wait_for_input,
    int trailing_newline, int wrap_voice_name) {
    const NamedVoice* voice;
    char buffer[1024] = { 0 };
    char parts[16][256] = { 0 };
    char wav_paths[16][MAX_PATH] = { 0 };
    int part_count = 0;
    int wav_count = 0;
    const char* p;
    va_list args_copy;
    int any_ok = 0;
    int i;

    if (automatic_test_mode) {
        wait_for_input = 0;
    }

    if (voice_name == NULL || format == NULL) {
        log_error("AUDIO", "echof_voice received a null argument");
        return;
    }

    voice = find_named_voice(voice_name);
    if (voice == NULL) {
        log_error("AUDIO", "named voice not found: %s", voice_name);
        va_copy(args_copy, args);
        echof_v(format, args_copy, wait_for_input);
        va_end(args_copy);
        return;
    }

    va_copy(args_copy, args);
    vsnprintf(buffer, sizeof(buffer), format, args_copy);
    va_end(args_copy);
    if (wrap_voice_name) {
        format_voice_display_buffer(voice_name, buffer, sizeof(buffer));
    }

    va_copy(args_copy, args);
    p = format;
    while (*p != '\0' && part_count < 16) {
        const char* pct = strchr(p, '%');
        if (pct == NULL) {
            append_part(parts, &part_count, p);
            break;
        }
        if (pct > p) {
            size_t len = (size_t)(pct - p);
            if (len >= 256)
                len = 255;
            memcpy(parts[part_count], p, len);
            parts[part_count][len] = '\0';
            part_count++;
        }
        if (pct[1] == '%') {
            append_part(parts, &part_count, "%");
            p = pct + 2;
        }
        else if (pct[1] == 's') {
            const char* s = va_arg(args_copy, const char*);
            append_part(parts, &part_count, s != NULL ? s : "");
            p = pct + 2;
        }
        else if (pct[1] == 'd' || pct[1] == 'i') {
            char num[32];
            snprintf(num, sizeof(num), "%d", va_arg(args_copy, int));
            append_part(parts, &part_count, num);
            p = pct + 2;
        }
        else {
            part_count = 0;
            append_part(parts, &part_count, buffer);
            break;
        }
    }
    va_end(args_copy);

    for (i = 0; i < part_count; i++) {
        int rc = prepare_aivis_wav(voice, parts[i], wav_paths[wav_count], sizeof(wav_paths[wav_count]));
        if (rc >= 1) {
            wav_count++;
            any_ok = 1;
        }
        else if (rc == 0) {
            any_ok = 1;
        }
    }

    if (any_ok) {
        play_and_typewriter_sync(buffer, wav_paths, wav_count, trailing_newline);
        if (wait_for_input && !g_voice_interrupted) {
            wait_for_input_line();
        }
        PlaySoundA(NULL, NULL, 0);
        return;
    }

    va_copy(args_copy, args);
    echof_v(format, args_copy, wait_for_input);
    va_end(args_copy);
}

void echof_voice(const char* voice_name, const char* format, ...) {
    va_list args;

    va_start(args, format);
    echof_voice_ex(voice_name, format, args, 1, 1, 1);
    va_end(args);
}

void echof_voice_parts(const char* voice_name, int part_count, ...) {
    const NamedVoice* voice;
    const char* parts[16] = { 0 };
    char buffer[1024] = { 0 };
    char wav_paths[16][MAX_PATH] = { 0 };
    int wav_count = 0;
    va_list args;
    int i;
    int any_ok = 0;

    if (voice_name == NULL || part_count <= 0) {
        return;
    }
    if (part_count > 16) {
        part_count = 16;
    }

    voice = find_named_voice(voice_name);
    if (voice == NULL) {
        log_error("AUDIO", "named voice not found: %s", voice_name);
    }

    va_start(args, part_count);
    for (i = 0; i < part_count; i++) {
        const char* p = va_arg(args, const char*);
        parts[i] = (p != NULL) ? p : "";
        strncat(buffer, parts[i], sizeof(buffer) - strlen(buffer) - 1);
    }
    va_end(args);
    format_voice_display_buffer(voice_name, buffer, sizeof(buffer));

    if (voice != NULL) {
        for (i = 0; i < part_count; i++) {
            int rc;
            if (parts[i][0] == '\0') {
                any_ok = 1;
                continue;
            }
            rc = prepare_aivis_wav(voice, parts[i], wav_paths[wav_count], sizeof(wav_paths[wav_count]));
            if (rc >= 1) {
                wav_count++;
                any_ok = 1;
            }
            else if (rc == 0) {
                any_ok = 1;
            }
        }
    }

    if (any_ok) {
        play_and_typewriter_sync(buffer, wav_paths, wav_count, 1);
        if (!g_voice_interrupted) {
            wait_for_input_line();
        }
        PlaySoundA(NULL, NULL, 0);
        return;
    }

    printf("%s\n", buffer);
    wait_for_input_line();
}

/* BGM再生開始 (ファイル名指定) */
static const char* resolve_audio_path(const char* filename, char* resolved, size_t resolved_size) {
    if (filename == NULL || filename[0] == '\0')
        return filename;
    if (strncmp(filename, "audio/", 6) == 0 || strncmp(filename, "audio\\", 6) == 0)
        return filename;
    if (snprintf(resolved, resolved_size, "audio/%s", filename) < 0)
        return filename;
    return resolved;
}

void play_bgm(const char* filename) {
#ifdef _WIN32
    char cmd[512];
    char resolved[512];
    const char* audio_path = resolve_audio_path(filename, resolved, sizeof(resolved));

    /* 既に鳴っているBGMがあれば停止して閉じる */
    mciSendString("stop my_bgm", NULL, 0, NULL);
    mciSendString("close my_bgm", NULL, 0, NULL);

    /* BGMファイルを開く (alias: my_bgm として登録) */
    sprintf(cmd, "open \"%s\" type mpegvideo alias my_bgm", audio_path);
    if (mciSendString(cmd, NULL, 0, NULL) != 0) {
        log_error("AUDIO", "failed to open BGM: %s", audio_path);
    }

    if (mciSendString("setaudio my_bgm volume to 300", NULL, 0, NULL) != 0) {
        log_error("AUDIO", "failed to set BGM volume: %s", audio_path);
    }

    /* ループ再生を開始 */
    if (mciSendString("play my_bgm repeat", NULL, 0, NULL) != 0) {
        log_error("AUDIO", "failed to play BGM: %s", audio_path);
    }
#else
    (void)filename;
#endif
}

#define SE_CHANNEL_COUNT 16

static int se_open[SE_CHANNEL_COUNT] = { 0 };
static int se_next_channel = 0;

static int is_wav_file(const char* filename) {
    const char* extension = strrchr(filename, '.');

    if (extension == NULL) {
        return 0;
    }

#if defined(__BORLANDC__)
    return stricmp(extension, ".wav") == 0;
#elif defined(_MSC_VER)
    return _stricmp(extension, ".wav") == 0;
#else
    return strcmp(extension, ".wav") == 0;
#endif
}

/* SEを一度だけ再生する */
void play_se(const char* filename) {
#ifdef _WIN32
    char alias[32];
    char command[1024];
    char resolved[512];
    const char* audio_path = resolve_audio_path(filename, resolved, sizeof(resolved));
    char status[32];
    int channel;
    int i;

    if (filename == NULL || filename[0] == '\0') {
        log_error("AUDIO", "SE filename is empty");
        return;
    }

    channel = -1;

    for (i = 0; i < SE_CHANNEL_COUNT; i++) {
        int candidate = (se_next_channel + i) % SE_CHANNEL_COUNT;

        sprintf(alias, "se_%d", candidate);

        if (!se_open[candidate]) {
            channel = candidate;
            break;
        }

        memset(status, 0, sizeof(status));

        sprintf(command, "status %s mode", alias);

        if (mciSendStringA(command, status, sizeof(status), NULL) != 0 || strcmp(status, "playing") != 0) {
            sprintf(command, "close %s", alias);
            mciSendStringA(command, NULL, 0, NULL);

            se_open[candidate] = 0;
            channel = candidate;
            break;
        }
    }

    if (channel < 0) {
        log_error("AUDIO", "no available SE channel for %s", filename);
        return;
    }

    se_next_channel = (channel + 1) % SE_CHANNEL_COUNT;

    sprintf(alias, "se_%d", channel);

    if (is_wav_file(audio_path)) {
        sprintf(command, "open \"%s\" type waveaudio alias %s", audio_path, alias);
    }
    else {
        sprintf(command, "open \"%s\" type mpegvideo alias %s", audio_path, alias);
    }

    if (mciSendStringA(command, NULL, 0, NULL) != 0) {
        log_error("AUDIO", "failed to open SE: %s", filename);
        se_open[channel] = 0;
        return;
    }

    sprintf(command, "play %s", alias);

    if (mciSendStringA(command, NULL, 0, NULL) != 0) {
        log_error("AUDIO", "failed to play SE: %s", filename);
        sprintf(command, "close %s", alias);
        mciSendStringA(command, NULL, 0, NULL);
        se_open[channel] = 0;
        return;
    }

    se_open[channel] = 1;
#else
    (void)filename;
#endif
}

/* 再生中のSEをすべて停止する */
void stop_se_all(void) {
#ifdef _WIN32
    char alias[32];
    char command[64];
    int i;

    for (i = 0; i < SE_CHANNEL_COUNT; i++) {
        sprintf(alias, "se_%d", i);

        sprintf(command, "stop %s", alias);
        mciSendStringA(command, NULL, 0, NULL);

        sprintf(command, "close %s", alias);
        mciSendStringA(command, NULL, 0, NULL);

        se_open[i] = 0;
    }
#endif
}

/* BGM停止 */
void stop_bgm(void) {
#ifdef _WIN32
    mciSendString("stop my_bgm", NULL, 0, NULL);
    mciSendString("close my_bgm", NULL, 0, NULL);
#endif
}

void cls(void) {
#ifdef _WIN32
    HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE);
    CONSOLE_SCREEN_BUFFER_INFO info;
    DWORD written;
    COORD origin = { 0, 0 };

    if (GetConsoleScreenBufferInfo(output, &info)) {
        DWORD cells = (DWORD)info.dwSize.X * (DWORD)info.dwSize.Y;
        FillConsoleOutputCharacterA(output, ' ', cells, origin, &written);
        FillConsoleOutputAttribute(output, info.wAttributes, cells, origin, &written);
        SetConsoleCursorPosition(output, origin);
        return;
    }
#endif
    printf("\033[2J\033[H");
}

int seek_level(void) {
    int EXP_A = 10;      // レベルアップに必要な経験値の増加量
    int EXP_B = 0;       // レベル1に必要な経験値
    int EXP_K = 3;       // レベルアップに必要な経験値の増加率
    int max_level = 100; // 最大レベル
    int atk_min = 5;
    int atk_max = 1000;
    int p = 2; // 累乗成長の指数
    double ratio = 0.0;
    double ratio2 = 0.0;

    int level_progress;
    int old_max_hp;
    int old_max_mp;
    int hp_increase;
    int mp_increase;
    double calculated_level;

    if (player_exp < EXP_B) {
        return 1;
    }

    // 逆算式: L = ((E - B) / A) ^ (1 / k) + 1
    calculated_level = pow(((double)player_exp - EXP_B) / EXP_A, 1.0 / EXP_K) + 1.0;

    if (player_level != (int)calculated_level) {
        player_level = (int)calculated_level;
        echof_voice_parts("ナレーション", 3, "レベルが", v_int(player_level), "に上がった！\n");

        ratio = (double)(player_level - 1) / (double)(max_level - 1);

        ap = atk_min + (atk_max - atk_min) * pow(ratio, p);
        if (current_weapon_id > 0) {
            change(current_weapon_id);
        }
        else {
            sum_ap = ap;
        }

        level_progress = player_level - 1;
        old_max_hp = player_max_hp;
        old_max_mp = player_max_mp;
        player_max_hp = 100 + 10 * level_progress + level_progress * level_progress / 10;
        player_max_mp = 50 + 2 * level_progress + level_progress * level_progress / 50;
        hp_increase = player_max_hp - old_max_hp;
        mp_increase = player_max_mp - old_max_mp;
        echof_voice_parts("ナレーション", 9, "HPが+", v_int(hp_increase), "で", v_int(player_max_hp), "になった！MPが+", v_int(mp_increase), "で", v_int(player_max_mp), "になった！\n");

        player_rest_mp = player_max_mp;
        player_rest_hp = player_max_hp;
        echof("HPとMPが全回復しました。\n");
    }

    return (int)calculated_level;
}

// atk^2 / (atk + def) の計算
int calc_atk_def(int atk, int def) {
    return atk * atk / (atk + def);
}

void fputs_string(char str[], FILE* fp) {
    fputs(str, fp);
    fputc('\n', fp);
}

void get_map_display_name(const char* map_path, char* name, size_t name_size) {
    const char* base_name = map_path;
    const char* separator;
    size_t name_length;

    if (name_size == 0)
        return;
    if (base_name == NULL)
        base_name = "";

    separator = strrchr(base_name, '/');
    if (separator == NULL || (strrchr(base_name, '\\') != NULL && strrchr(base_name, '\\') > separator))
        separator = strrchr(base_name, '\\');
    if (separator != NULL)
        base_name = separator + 1;

    name_length = strlen(base_name);
    if (name_length >= 4 && strcmp(base_name + name_length - 4, ".txt") == 0)
        name_length -= 4;
    if (name_length >= name_size)
        name_length = name_size - 1;
    memmove(name, base_name, name_length);
    name[name_length] = '\0';
}