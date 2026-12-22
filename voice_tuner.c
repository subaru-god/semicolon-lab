#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif

#include <windows.h>
#include <commctrl.h>
#include <mmsystem.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define MAX_VOICES 64
#define MAX_NAME_LEN 64
#define MAX_MODEL_LEN 64
#define MAX_STYLE_LEN 64
#define MAX_SPEAKERS 128

enum {
    IDC_VOICE_LIST = 101,
    IDC_NAME_EDIT,
    IDC_MODEL_COMBO,
    IDC_STYLE_COMBO,
    IDC_SPEED_BAR,
    IDC_PITCH_BAR,
    IDC_INTONATION_BAR,
    IDC_VOLUME_BAR,
    IDC_SPEED_VAL,
    IDC_PITCH_VAL,
    IDC_INTONATION_VAL,
    IDC_VOLUME_VAL,
    IDC_SPEED_RESET,
    IDC_PITCH_RESET,
    IDC_INTONATION_RESET,
    IDC_VOLUME_RESET,
    IDC_TEST_EDIT,
    IDC_PLAY_BTN,
    IDC_ADD_BTN,
    IDC_DEL_BTN,
    IDC_RELOAD_BTN,
    IDC_SAVE_BTN,
    IDC_STATUS_LABEL,
    WM_APP_PLAY_DONE = WM_APP + 1
};

typedef struct {
    wchar_t name[MAX_NAME_LEN];
    wchar_t model[MAX_MODEL_LEN];
    wchar_t style[MAX_STYLE_LEN];
    double speed;
    double pitch;
    double intonation;
    double volume;
    int matched_in_file;
    int line_start;
    int line_end;
} VoiceEntry;

typedef struct {
    const wchar_t* model;
    const wchar_t* style;
    int speaker_id;
} SpeakerDef;

static const SpeakerDef g_speakers[MAX_SPEAKERS] = {
    // まお
    { L"まお", L"ノーマル", 888753760 },
    { L"まお", L"ふつー", 888753761 },
    { L"まお", L"あまあま", 888753762 },
    { L"まお", L"おちつき", 888753763 },
    { L"まお", L"からかい", 888753764 },
    { L"まお", L"せつなめ", 888753765 },
    // ろてじん（長老ボイス）
    { L"ろてじん（長老ボイス）", L"ノーマル", 391794336 },
    // コハク
    { L"コハク", L"ノーマル", 1878365376 },
    { L"コハク", L"あまあま", 1878365377 },
    { L"コハク", L"せつなめ", 1878365378 },
    { L"コハク", L"ねむたい", 1878365379 },
    // 澤原 玄二郎
    { L"澤原 玄二郎", L"ノーマル", 2029042368 },
    { L"澤原 玄二郎", L"close", 2029042369 },
    { L"澤原 玄二郎", L"close-shout", 2029042370 },
    { L"澤原 玄二郎", L"far", 2029042371 },
    { L"澤原 玄二郎", L"far-shout", 2029042372 },
    // 花音
    { L"花音", L"ノーマル", 1325133120 },
    // 阿井田 茂
    { L"阿井田 茂", L"ノーマル", 1310138976 },
    { L"阿井田 茂", L"Calm", 1310138977 },
    { L"阿井田 茂", L"Far", 1310138978 },
    { L"阿井田 茂", L"Heavy", 1310138979 },
    { L"阿井田 茂", L"Mid", 1310138980 },
    { L"阿井田 茂", L"Shout", 1310138981 },
    { L"阿井田 茂", L"Surprise", 1310138982 },
    { NULL, NULL, -1 }
};

typedef struct {
    HWND hwnd;
    wchar_t sys_c_path[MAX_PATH];
    char* raw_file_data;
    size_t raw_file_len;
    VoiceEntry voices[MAX_VOICES];
    int voice_count;
    int current_idx;
    int updating_ui;
    int playing_thread_active;

    HWND hList;
    HWND hNameEdit;
    HWND hModelCombo;
    HWND hStyleCombo;
    HWND hSpeedBar, hPitchBar, hIntonationBar, hVolumeBar;
    HWND hSpeedVal, hPitchVal, hIntonationVal, hVolumeVal;
    HWND hTestEdit;
    HWND hPlayBtn;
    HWND hStatus;
} AppState;

static AppState g_app;

typedef struct {
    int speaker_id;
    double speed;
    double pitch;
    double intonation;
    double volume;
    wchar_t text[512];
    wchar_t engine_exe[MAX_PATH];
    wchar_t wav_path[MAX_PATH];
    wchar_t error_msg[256];
    int ok;
} PlayJob;

static void set_status(const wchar_t* msg) {
    if (g_app.hStatus) {
        SetWindowTextW(g_app.hStatus, msg);
    }
}

static int find_speaker_id(const wchar_t* model, const wchar_t* style) {
    int i;
    for (i = 0; g_speakers[i].model != NULL; i++) {
        if (wcscmp(g_speakers[i].model, model) == 0 &&
            wcscmp(g_speakers[i].style, style) == 0) {
            return g_speakers[i].speaker_id;
        }
    }
    return -1;
}

static int val_to_pos(const wchar_t* kind, double v) {
    if (wcscmp(kind, L"pitch") == 0) {
        double norm = (v + 0.15) / 0.30;
        int pos = (int)(norm * 200.0 + (norm >= 0 ? 0.5 : -0.5));
        if (pos < 0) pos = 0;
        if (pos > 200) pos = 200;
        return pos;
    }
    {
        int pos = (int)(v * 100.0 + 0.5);
        if (pos < 0) pos = 0;
        if (pos > 200) pos = 200;
        return pos;
    }
}

static double pos_to_val(const wchar_t* kind, int pos) {
    if (wcscmp(kind, L"pitch") == 0) {
        return -0.15 + ((double)pos / 200.0) * 0.30;
    }
    return (double)pos / 100.0;
}

static void update_slider_label(HWND hLabel, double val) {
    wchar_t buf[32];
    swprintf(buf, 32, L"%.2f", val);
    SetWindowTextW(hLabel, buf);
}

static void populate_models(void) {
    int i, j;
    SendMessageW(g_app.hModelCombo, CB_RESETCONTENT, 0, 0);
    for (i = 0; g_speakers[i].model != NULL; i++) {
        int duplicate = 0;
        for (j = 0; j < i; j++) {
            if (wcscmp(g_speakers[j].model, g_speakers[i].model) == 0) {
                duplicate = 1;
                break;
            }
        }
        if (!duplicate) {
            SendMessageW(g_app.hModelCombo, CB_ADDSTRING, 0, (LPARAM)g_speakers[i].model);
        }
    }
}

static void populate_styles(const wchar_t* model, const wchar_t* select_style) {
    int i;
    int sel_idx = 0;
    int added = 0;
    SendMessageW(g_app.hStyleCombo, CB_RESETCONTENT, 0, 0);
    for (i = 0; g_speakers[i].model != NULL; i++) {
        if (wcscmp(g_speakers[i].model, model) == 0) {
            SendMessageW(g_app.hStyleCombo, CB_ADDSTRING, 0, (LPARAM)g_speakers[i].style);
            if (select_style && wcscmp(g_speakers[i].style, select_style) == 0) {
                sel_idx = added;
            }
            added++;
        }
    }
    if (added > 0) {
        SendMessageW(g_app.hStyleCombo, CB_SETCURSEL, (WPARAM)sel_idx, 0);
    }
}

static void rebuild_voice_listbox(int select_index) {
    int i;
    SendMessageW(g_app.hList, LB_RESETCONTENT, 0, 0);
    for (i = 0; i < g_app.voice_count; i++) {
        SendMessageW(g_app.hList, LB_ADDSTRING, 0, (LPARAM)g_app.voices[i].name);
    }
    if (g_app.voice_count > 0) {
        if (select_index < 0) select_index = 0;
        if (select_index >= g_app.voice_count) select_index = g_app.voice_count - 1;
        SendMessageW(g_app.hList, LB_SETCURSEL, (WPARAM)select_index, 0);
    }
}

static void load_voice_to_controls(int idx) {
    VoiceEntry* v;
    int m_idx;

    g_app.updating_ui = 1;
    if (idx < 0 || idx >= g_app.voice_count) {
        SetWindowTextW(g_app.hNameEdit, L"");
        SendMessageW(g_app.hSpeedBar, TBM_SETPOS, TRUE, val_to_pos(L"speed", 1.0));
        SendMessageW(g_app.hPitchBar, TBM_SETPOS, TRUE, val_to_pos(L"pitch", 0.0));
        SendMessageW(g_app.hIntonationBar, TBM_SETPOS, TRUE, val_to_pos(L"intonation", 1.0));
        SendMessageW(g_app.hVolumeBar, TBM_SETPOS, TRUE, val_to_pos(L"volume", 1.0));
        update_slider_label(g_app.hSpeedVal, 1.0);
        update_slider_label(g_app.hPitchVal, 0.0);
        update_slider_label(g_app.hIntonationVal, 1.0);
        update_slider_label(g_app.hVolumeVal, 1.0);
        g_app.updating_ui = 0;
        return;
    }

    v = &g_app.voices[idx];
    SetWindowTextW(g_app.hNameEdit, v->name);

    m_idx = (int)SendMessageW(g_app.hModelCombo, CB_FINDSTRINGEXACT, (WPARAM)-1, (LPARAM)v->model);
    if (m_idx == CB_ERR) {
        SendMessageW(g_app.hModelCombo, CB_ADDSTRING, 0, (LPARAM)v->model);
        m_idx = (int)SendMessageW(g_app.hModelCombo, CB_FINDSTRINGEXACT, (WPARAM)-1, (LPARAM)v->model);
    }
    if (m_idx != CB_ERR) {
        SendMessageW(g_app.hModelCombo, CB_SETCURSEL, (WPARAM)m_idx, 0);
    }
    populate_styles(v->model, v->style);

    SendMessageW(g_app.hSpeedBar, TBM_SETPOS, TRUE, val_to_pos(L"speed", v->speed));
    SendMessageW(g_app.hPitchBar, TBM_SETPOS, TRUE, val_to_pos(L"pitch", v->pitch));
    SendMessageW(g_app.hIntonationBar, TBM_SETPOS, TRUE, val_to_pos(L"intonation", v->intonation));
    SendMessageW(g_app.hVolumeBar, TBM_SETPOS, TRUE, val_to_pos(L"volume", v->volume));

    update_slider_label(g_app.hSpeedVal, v->speed);
    update_slider_label(g_app.hPitchVal, v->pitch);
    update_slider_label(g_app.hIntonationVal, v->intonation);
    update_slider_label(g_app.hVolumeVal, v->volume);
    g_app.updating_ui = 0;
}

static void commit_controls_to_voice(int idx) {
    VoiceEntry* v;
    wchar_t name_buf[MAX_NAME_LEN];
    wchar_t model_buf[MAX_MODEL_LEN];
    wchar_t style_buf[MAX_STYLE_LEN];
    wchar_t cur_list_item[MAX_NAME_LEN];

    if (g_app.updating_ui || idx < 0 || idx >= g_app.voice_count) {
        return;
    }
    v = &g_app.voices[idx];

    GetWindowTextW(g_app.hNameEdit, name_buf, MAX_NAME_LEN);
    GetWindowTextW(g_app.hModelCombo, model_buf, MAX_MODEL_LEN);
    GetWindowTextW(g_app.hStyleCombo, style_buf, MAX_STYLE_LEN);

    if (name_buf[0] != L'\0') {
        wcscpy(v->name, name_buf);
    }
    if (model_buf[0] != L'\0') {
        wcscpy(v->model, model_buf);
    }
    if (style_buf[0] != L'\0') {
        wcscpy(v->style, style_buf);
    }

    v->speed = pos_to_val(L"speed", (int)SendMessageW(g_app.hSpeedBar, TBM_GETPOS, 0, 0));
    v->pitch = pos_to_val(L"pitch", (int)SendMessageW(g_app.hPitchBar, TBM_GETPOS, 0, 0));
    v->intonation = pos_to_val(L"intonation", (int)SendMessageW(g_app.hIntonationBar, TBM_GETPOS, 0, 0));
    v->volume = pos_to_val(L"volume", (int)SendMessageW(g_app.hVolumeBar, TBM_GETPOS, 0, 0));

    update_slider_label(g_app.hSpeedVal, v->speed);
    update_slider_label(g_app.hPitchVal, v->pitch);
    update_slider_label(g_app.hIntonationVal, v->intonation);
    update_slider_label(g_app.hVolumeVal, v->volume);

    cur_list_item[0] = L'\0';
    SendMessageW(g_app.hList, LB_GETTEXT, (WPARAM)idx, (LPARAM)cur_list_item);
    if (wcscmp(cur_list_item, v->name) != 0) {
        g_app.updating_ui = 1;
        SendMessageW(g_app.hList, LB_DELETESTRING, (WPARAM)idx, 0);
        SendMessageW(g_app.hList, LB_INSERTSTRING, (WPARAM)idx, (LPARAM)v->name);
        SendMessageW(g_app.hList, LB_SETCURSEL, (WPARAM)idx, 0);
        g_app.updating_ui = 0;
    }
}

static char* read_entire_file(const wchar_t* path, size_t* out_len) {
    FILE* fp = _wfopen(path, L"rb");
    char* buf;
    long sz;
    size_t n;

    if (!fp) return NULL;
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return NULL;
    }
    sz = ftell(fp);
    if (sz < 0) {
        fclose(fp);
        return NULL;
    }
    rewind(fp);
    buf = (char*)malloc((size_t)sz + 1);
    if (!buf) {
        fclose(fp);
        return NULL;
    }
    n = fread(buf, 1, (size_t)sz, fp);
    fclose(fp);
    buf[n] = '\0';
    if (out_len) *out_len = n;
    return buf;
}

static int cp932_to_wide(const char* src, wchar_t* dst, int dst_cap) {
    int r = MultiByteToWideChar(932, 0, src, -1, dst, dst_cap);
    if (r <= 0 && dst_cap > 0) dst[0] = L'\0';
    return r > 0;
}

static int wide_to_cp932(const wchar_t* src, char* dst, int dst_cap) {
    int r = WideCharToMultiByte(932, 0, src, -1, dst, dst_cap, NULL, NULL);
    if (r <= 0 && dst_cap > 0) dst[0] = '\0';
    return r > 0;
}

static int wide_to_utf8(const wchar_t* src, char* dst, int dst_cap) {
    int r = WideCharToMultiByte(CP_UTF8, 0, src, -1, dst, dst_cap, NULL, NULL);
    if (r <= 0 && dst_cap > 0) dst[0] = '\0';
    return r > 0;
}

static int parse_voice_line(const char* line_ptr, size_t line_len, VoiceEntry* out) {
    char copy[1024];
    const char* p;
    const char* args[3];
    size_t arg_lens[3];
    int q;
    double sp, pi, in_v, vo;
    const char* after_style;
    char name_c[256], model_c[256], style_c[256];

    if (line_len == 0 || line_len >= sizeof(copy)) return 0;
    memcpy(copy, line_ptr, line_len);
    copy[line_len] = '\0';

    p = strstr(copy, "register_named_voice_ex(");
    if (!p) return 0;
    p += strlen("register_named_voice_ex(");

    for (q = 0; q < 3; q++) {
        const char* start_q = strchr(p, '"');
        const char* cur;
        if (!start_q) return 0;
        cur = start_q + 1;
        while (*cur) {
            if (*cur == '\\' && cur[1] != '\0') {
                cur += 2;
                continue;
            }
            if (*cur == '"') break;
            cur++;
        }
        if (*cur != '"') return 0;
        args[q] = start_q + 1;
        arg_lens[q] = (size_t)(cur - (start_q + 1));
        p = cur + 1;
    }

    after_style = strchr(p, ',');
    if (!after_style) return 0;
    if (sscanf(after_style + 1, " %lf , %lf , %lf , %lf", &sp, &pi, &in_v, &vo) != 4) {
        return 0;
    }

    if (arg_lens[0] >= sizeof(name_c) || arg_lens[1] >= sizeof(model_c) || arg_lens[2] >= sizeof(style_c)) {
        return 0;
    }
    memcpy(name_c, args[0], arg_lens[0]);
    name_c[arg_lens[0]] = '\0';
    memcpy(model_c, args[1], arg_lens[1]);
    model_c[arg_lens[1]] = '\0';
    memcpy(style_c, args[2], arg_lens[2]);
    style_c[arg_lens[2]] = '\0';

    memset(out, 0, sizeof(*out));
    cp932_to_wide(name_c, out->name, MAX_NAME_LEN);
    cp932_to_wide(model_c, out->model, MAX_MODEL_LEN);
    cp932_to_wide(style_c, out->style, MAX_STYLE_LEN);
    out->speed = sp;
    out->pitch = pi;
    out->intonation = in_v;
    out->volume = vo;
    out->matched_in_file = 1;
    return 1;
}

static int reload_from_sys_c(void) {
    size_t len = 0;
    char* data = read_entire_file(g_app.sys_c_path, &len);
    const char* cur;
    const char* end;

    if (!data) {
        MessageBoxW(g_app.hwnd, L"sys.c を読み込めませんでした。", L"読み込みエラー", MB_ICONERROR);
        return 0;
    }

    free(g_app.raw_file_data);
    g_app.raw_file_data = data;
    g_app.raw_file_len = len;
    g_app.voice_count = 0;

    cur = data;
    end = data + len;
    while (cur < end && g_app.voice_count < MAX_VOICES) {
        const char* nl = (const char*)memchr(cur, '\n', (size_t)(end - cur));
        size_t span_len = nl ? (size_t)((nl + 1) - cur) : (size_t)(end - cur);
        VoiceEntry parsed;
        if (parse_voice_line(cur, span_len, &parsed)) {
            parsed.line_start = (int)(cur - data);
            parsed.line_end = (int)((cur - data) + (int)span_len);
            g_app.voices[g_app.voice_count++] = parsed;
        }
        cur += span_len;
    }

    g_app.current_idx = (g_app.voice_count > 0) ? 0 : -1;
    rebuild_voice_listbox(g_app.current_idx);
    load_voice_to_controls(g_app.current_idx);
    set_status(L"sys.c から音声定義を読み込みました。");
    return 1;
}

static void format_voice_line_cp932(const VoiceEntry* v, const char* eol, char* out, size_t out_cap) {
    char n_c[MAX_NAME_LEN * 2];
    char m_c[MAX_MODEL_LEN * 2];
    char s_c[MAX_STYLE_LEN * 2];
    wide_to_cp932(v->name, n_c, sizeof(n_c));
    wide_to_cp932(v->model, m_c, sizeof(m_c));
    wide_to_cp932(v->style, s_c, sizeof(s_c));
    snprintf(out, out_cap,
        "    register_named_voice_ex(\"%s\", \"%s\", \"%s\", %.2f, %.2f, %.2f, %.2f);%s",
        n_c, m_c, s_c, v->speed, v->pitch, v->intonation, v->volume, eol);
}

static int save_to_sys_c(void) {
    const char* src = g_app.raw_file_data;
    size_t src_len = g_app.raw_file_len;
    const char* eol = strstr(src, "\r\n") ? "\r\n" : "\n";
    char* out_buf;
    size_t out_cap;
    size_t out_len = 0;
    const char* cur = src;
    const char* end = src + src_len;
    int i;
    FILE* fp;

    if (!src || src_len == 0) {
        MessageBoxW(g_app.hwnd, L"保存元のファイルデータがありません。", L"保存エラー", MB_ICONERROR);
        return 0;
    }

    out_cap = src_len + 8192;
    out_buf = (char*)malloc(out_cap);
    if (!out_buf) return 0;

    while (cur < end) {
        const char* nl = (const char*)memchr(cur, '\n', (size_t)(end - cur));
        size_t span_len = nl ? (size_t)((nl + 1) - cur) : (size_t)(end - cur);
        int line_pos = (int)(cur - src);
        int matched_idx = -1;

        for (i = 0; i < g_app.voice_count; i++) {
            if (g_app.voices[i].matched_in_file && g_app.voices[i].line_start == line_pos) {
                matched_idx = i;
                break;
            }
        }

        if (matched_idx >= 0) {
            char line_out[1024];
            size_t l_len;
            format_voice_line_cp932(&g_app.voices[matched_idx], eol, line_out, sizeof(line_out));
            l_len = strlen(line_out);
            memcpy(out_buf + out_len, line_out, l_len);
            out_len += l_len;
        }
        else {
            VoiceEntry dummy;
            if (!parse_voice_line(cur, span_len, &dummy)) {
                memcpy(out_buf + out_len, cur, span_len);
                out_len += span_len;
            }
        }

        if (strstr(cur, "ensure_aivis_engine_running();") != NULL) {
            for (i = 0; i < g_app.voice_count; i++) {
                if (!g_app.voices[i].matched_in_file) {
                    char line_out[1024];
                    size_t l_len;
                    format_voice_line_cp932(&g_app.voices[i], eol, line_out, sizeof(line_out));
                    l_len = strlen(line_out);
                    memcpy(out_buf + out_len, line_out, l_len);
                    out_len += l_len;
                }
            }
        }

        cur += span_len;
    }

    fp = _wfopen(g_app.sys_c_path, L"wb");
    if (!fp) {
        free(out_buf);
        MessageBoxW(g_app.hwnd, L"sys.c への書き込みに失敗しました。", L"保存エラー", MB_ICONERROR);
        return 0;
    }
    fwrite(out_buf, 1, out_len, fp);
    fclose(fp);
    free(out_buf);

    return reload_from_sys_c();
}

static void run_hidden_cmd(const wchar_t* cmd_w) {
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    wchar_t cmd_copy[4096];

    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    ZeroMemory(&pi, sizeof(pi));
    wcsncpy(cmd_copy, cmd_w, 4095);
    cmd_copy[4095] = L'\0';

    if (CreateProcessW(NULL, cmd_copy, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
        WaitForSingleObject(pi.hProcess, 60000);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }
}

static int is_engine_ready(void) {
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    wchar_t cmd[] = L"curl.exe -s -f --max-time 1 http://127.0.0.1:10101/version";
    DWORD code = 1;

    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    ZeroMemory(&pi, sizeof(pi));

    if (!CreateProcessW(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
        return 0;
    }
    WaitForSingleObject(pi.hProcess, 2000);
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return code == 0;
}

static DWORD WINAPI play_test_thread(LPVOID param) {
    PlayJob* job = (PlayJob*)param;
    wchar_t temp_txt[MAX_PATH];
    wchar_t temp_dir[MAX_PATH];
    FILE* fp;
    char utf8_text[2048];
    wchar_t ps_cmd[4096];
    DWORD tick;

    if (!is_engine_ready()) {
        STARTUPINFOW si;
        PROCESS_INFORMATION pi;
        wchar_t exe_cmd[MAX_PATH + 16];
        wchar_t work_dir[MAX_PATH];

        if (GetFileAttributesW(job->engine_exe) == INVALID_FILE_ATTRIBUTES) {
            wcscpy(job->error_msg, L"AivisSpeech-Engine\\run.exe が見つかりません。");
            PostMessageW(g_app.hwnd, WM_APP_PLAY_DONE, 0, (LPARAM)job);
            return 0;
        }
        wcsncpy(work_dir, job->engine_exe, MAX_PATH - 1);
        work_dir[MAX_PATH - 1] = L'\0';
        {
            wchar_t* slash = wcsrchr(work_dir, L'\\');
            if (slash) *slash = L'\0';
        }
        ZeroMemory(&si, sizeof(si));
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        ZeroMemory(&pi, sizeof(pi));
        swprintf(exe_cmd, MAX_PATH + 16, L"\"%s\"", job->engine_exe);
        if (CreateProcessW(job->engine_exe, exe_cmd, NULL, NULL, FALSE,
            CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP, NULL, work_dir, &si, &pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
        tick = GetTickCount();
        while (!is_engine_ready()) {
            if (GetTickCount() - tick > 60000) {
                wcscpy(job->error_msg, L"AivisSpeech-Engine の起動がタイムアウトしました。");
                PostMessageW(g_app.hwnd, WM_APP_PLAY_DONE, 0, (LPARAM)job);
                return 0;
            }
            Sleep(500);
        }
    }

    GetTempPathW(MAX_PATH, temp_dir);
    swprintf(temp_txt, MAX_PATH, L"%svoice_tuner_test.txt", temp_dir);
    swprintf(job->wav_path, MAX_PATH, L"%svoice_tuner_test.wav", temp_dir);
    DeleteFileW(job->wav_path);

    wide_to_utf8(job->text, utf8_text, sizeof(utf8_text));
    fp = _wfopen(temp_txt, L"wb");
    if (!fp) {
        wcscpy(job->error_msg, L"一時テキストファイルを作成できませんでした。");
        PostMessageW(g_app.hwnd, WM_APP_PLAY_DONE, 0, (LPARAM)job);
        return 0;
    }
    fwrite(utf8_text, 1, strlen(utf8_text), fp);
    fclose(fp);

    swprintf(ps_cmd, 4096,
        L"powershell.exe -NoProfile -ExecutionPolicy Bypass -Command \""
        L"$wc = New-Object System.Net.WebClient; "
        L"$wc.Encoding = [System.Text.Encoding]::UTF8; "
        L"$t = [System.IO.File]::ReadAllText('%s', [System.Text.Encoding]::UTF8); "
        L"$et = [System.Uri]::EscapeDataString($t); "
        L"$q = ($wc.UploadString('http://127.0.0.1:10101/audio_query?speaker=%d&text=' + $et, 'POST', '')) | ConvertFrom-Json; "
        L"$q.speedScale = %.2f; $q.pitchScale = %.2f; $q.intonationScale = %.2f; $q.volumeScale = %.2f; "
        L"$body = $q | ConvertTo-Json -Depth 10 -Compress; "
        L"$wc.Headers['Content-Type'] = 'application/json; charset=utf-8'; "
        L"$wav = $wc.UploadData('http://127.0.0.1:10101/synthesis?speaker=%d', 'POST', [System.Text.Encoding]::UTF8.GetBytes($body)); "
        L"[System.IO.File]::WriteAllBytes('%s', $wav)\"",
        temp_txt, job->speaker_id, job->speed, job->pitch, job->intonation, job->volume,
        job->speaker_id, job->wav_path);

    run_hidden_cmd(ps_cmd);

    if (GetFileAttributesW(job->wav_path) == INVALID_FILE_ATTRIBUTES) {
        wcscpy(job->error_msg, L"音声合成に失敗しました。モデルとスタイルを確認してください。");
        PostMessageW(g_app.hwnd, WM_APP_PLAY_DONE, 0, (LPARAM)job);
        return 0;
    }

    PlaySoundW(job->wav_path, NULL, SND_FILENAME | SND_NODEFAULT);
    DeleteFileW(job->wav_path);
    job->ok = 1;
    PostMessageW(g_app.hwnd, WM_APP_PLAY_DONE, 1, (LPARAM)job);
    return 0;
}

static void start_play_test(void) {
    VoiceEntry* v;
    int sp_id;
    PlayJob* job;
    HANDLE th;

    if (g_app.playing_thread_active) {
        return;
    }
    commit_controls_to_voice(g_app.current_idx);
    if (g_app.current_idx < 0 || g_app.current_idx >= g_app.voice_count) {
        MessageBoxW(g_app.hwnd, L"音声を選択してください。", L"テスト再生", MB_ICONWARNING);
        return;
    }

    v = &g_app.voices[g_app.current_idx];
    sp_id = find_speaker_id(v->model, v->style);
    if (sp_id < 0) {
        MessageBoxW(g_app.hwnd, L"対応するスピーカーIDが見つかりません。", L"テスト再生", MB_ICONWARNING);
        return;
    }

    job = (PlayJob*)calloc(1, sizeof(PlayJob));
    if (!job) return;
    job->speaker_id = sp_id;
    job->speed = v->speed;
    job->pitch = v->pitch;
    job->intonation = v->intonation;
    job->volume = v->volume;
    GetWindowTextW(g_app.hTestEdit, job->text, 512);
    if (job->text[0] == L'\0') {
        wcscpy(job->text, L"これは音声テストです。");
    }
    GetModuleFileNameW(NULL, job->engine_exe, MAX_PATH);
    {
        wchar_t* slash = wcsrchr(job->engine_exe, L'\\');
        if (slash) {
            wcscpy(slash + 1, L"AivisSpeech-Engine\\run.exe");
        }
    }

    g_app.playing_thread_active = 1;
    EnableWindow(g_app.hPlayBtn, FALSE);
    set_status(L"テスト音声を生成・再生中...");

    th = CreateThread(NULL, 0, play_test_thread, job, 0, NULL);
    if (!th) {
        free(job);
        g_app.playing_thread_active = 0;
        EnableWindow(g_app.hPlayBtn, TRUE);
        return;
    }
    CloseHandle(th);
}

static BOOL CALLBACK apply_font_cb(HWND child, LPARAM font_param) {
    SendMessageW(child, WM_SETFONT, (WPARAM)font_param, TRUE);
    return TRUE;
}

static void create_ui(HWND hwnd) {
    HFONT hFont = (HFONT)GetStockObject(DEFAULT_GUI_FONT);

    CreateWindowW(L"STATIC", L"登録済み音声", WS_CHILD | WS_VISIBLE,
        14, 12, 180, 20, hwnd, NULL, NULL, NULL);
    g_app.hList = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", NULL,
        WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOTIFY,
        14, 34, 190, 380, hwnd, (HMENU)IDC_VOICE_LIST, NULL, NULL);

    CreateWindowW(L"BUTTON", L"音声設定", WS_CHILD | WS_VISIBLE | BS_GROUPBOX,
        218, 12, 570, 402, hwnd, NULL, NULL, NULL);

    CreateWindowW(L"STATIC", L"人物名", WS_CHILD | WS_VISIBLE,
        236, 42, 70, 22, hwnd, NULL, NULL, NULL);
    g_app.hNameEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
        316, 40, 220, 24, hwnd, (HMENU)IDC_NAME_EDIT, NULL, NULL);

    CreateWindowW(L"STATIC", L"モデル", WS_CHILD | WS_VISIBLE,
        236, 76, 70, 22, hwnd, NULL, NULL, NULL);
    g_app.hModelCombo = CreateWindowW(L"COMBOBOX", NULL,
        WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
        316, 74, 260, 200, hwnd, (HMENU)IDC_MODEL_COMBO, NULL, NULL);

    CreateWindowW(L"STATIC", L"スタイル", WS_CHILD | WS_VISIBLE,
        236, 110, 70, 22, hwnd, NULL, NULL, NULL);
    g_app.hStyleCombo = CreateWindowW(L"COMBOBOX", NULL,
        WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
        316, 108, 260, 200, hwnd, (HMENU)IDC_STYLE_COMBO, NULL, NULL);

    CreateWindowW(L"BUTTON", L"パラメータ調整", WS_CHILD | WS_VISIBLE | BS_GROUPBOX,
        234, 146, 538, 175, hwnd, NULL, NULL, NULL);

    {
        const wchar_t* labels[4] = { L"話速", L"音程", L"抑揚", L"音量" };
        int bar_ids[4] = { IDC_SPEED_BAR, IDC_PITCH_BAR, IDC_INTONATION_BAR, IDC_VOLUME_BAR };
        int val_ids[4] = { IDC_SPEED_VAL, IDC_PITCH_VAL, IDC_INTONATION_VAL, IDC_VOLUME_VAL };
        int rst_ids[4] = { IDC_SPEED_RESET, IDC_PITCH_RESET, IDC_INTONATION_RESET, IDC_VOLUME_RESET };
        HWND* bars[4] = { &g_app.hSpeedBar, &g_app.hPitchBar, &g_app.hIntonationBar, &g_app.hVolumeBar };
        HWND* vals[4] = { &g_app.hSpeedVal, &g_app.hPitchVal, &g_app.hIntonationVal, &g_app.hVolumeVal };
        int i;

        for (i = 0; i < 4; i++) {
            int y = 172 + i * 34;
            CreateWindowW(L"STATIC", labels[i], WS_CHILD | WS_VISIBLE,
                248, y + 4, 52, 20, hwnd, NULL, NULL, NULL);
            *bars[i] = CreateWindowW(TRACKBAR_CLASSW, NULL,
                WS_CHILD | WS_VISIBLE | TBS_HORZ | TBS_NOTICKS,
                306, y, 330, 26, hwnd, (HMENU)(INT_PTR)bar_ids[i], NULL, NULL);
            SendMessageW(*bars[i], TBM_SETRANGE, TRUE, MAKELONG(0, 200));
            *vals[i] = CreateWindowW(L"STATIC", L"1.00", WS_CHILD | WS_VISIBLE | SS_RIGHT,
                644, y + 4, 48, 20, hwnd, (HMENU)(INT_PTR)val_ids[i], NULL, NULL);
            CreateWindowW(L"BUTTON", L"戻す", WS_CHILD | WS_VISIBLE,
                702, y + 1, 56, 24, hwnd, (HMENU)(INT_PTR)rst_ids[i], NULL, NULL);
        }
    }

    CreateWindowW(L"BUTTON", L"テスト再生", WS_CHILD | WS_VISIBLE | BS_GROUPBOX,
        234, 332, 538, 68, hwnd, NULL, NULL, NULL);
    g_app.hTestEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"これは音声テストです。",
        WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
        248, 358, 410, 26, hwnd, (HMENU)IDC_TEST_EDIT, NULL, NULL);
    g_app.hPlayBtn = CreateWindowW(L"BUTTON", L"再生", WS_CHILD | WS_VISIBLE,
        668, 358, 90, 26, hwnd, (HMENU)IDC_PLAY_BTN, NULL, NULL);

    g_app.hStatus = CreateWindowW(L"STATIC", L"準備完了", WS_CHILD | WS_VISIBLE,
        14, 430, 390, 24, hwnd, (HMENU)IDC_STATUS_LABEL, NULL, NULL);

    CreateWindowW(L"BUTTON", L"新規追加", WS_CHILD | WS_VISIBLE,
        412, 426, 86, 28, hwnd, (HMENU)IDC_ADD_BTN, NULL, NULL);
    CreateWindowW(L"BUTTON", L"削除", WS_CHILD | WS_VISIBLE,
        504, 426, 74, 28, hwnd, (HMENU)IDC_DEL_BTN, NULL, NULL);
    CreateWindowW(L"BUTTON", L"再読み込み", WS_CHILD | WS_VISIBLE,
        584, 426, 94, 28, hwnd, (HMENU)IDC_RELOAD_BTN, NULL, NULL);
    CreateWindowW(L"BUTTON", L"sys.c に保存", WS_CHILD | WS_VISIBLE,
        684, 426, 104, 28, hwnd, (HMENU)IDC_SAVE_BTN, NULL, NULL);

    EnumChildWindows(hwnd, apply_font_cb, (LPARAM)hFont);
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE:
        g_app.hwnd = hwnd;
        create_ui(hwnd);
        populate_models();
        reload_from_sys_c();
        return 0;

    case WM_HSCROLL:
        commit_controls_to_voice(g_app.current_idx);
        return 0;

    case WM_COMMAND: {
        int id = LOWORD(wParam);
        int code = HIWORD(wParam);

        if (id == IDC_VOICE_LIST && code == LBN_SELCHANGE) {
            int sel = (int)SendMessageW(g_app.hList, LB_GETCURSEL, 0, 0);
            if (sel != LB_ERR && sel != g_app.current_idx) {
                commit_controls_to_voice(g_app.current_idx);
                g_app.current_idx = sel;
                load_voice_to_controls(g_app.current_idx);
            }
        }
        else if (id == IDC_MODEL_COMBO && code == CBN_SELCHANGE) {
            int m_sel = (int)SendMessageW(g_app.hModelCombo, CB_GETCURSEL, 0, 0);
            if (m_sel != CB_ERR) {
                wchar_t m_buf[MAX_MODEL_LEN];
                SendMessageW(g_app.hModelCombo, CB_GETLBTEXT, (WPARAM)m_sel, (LPARAM)m_buf);
                populate_styles(m_buf, NULL);
                commit_controls_to_voice(g_app.current_idx);
            }
        }
        else if (id == IDC_STYLE_COMBO && code == CBN_SELCHANGE) {
            commit_controls_to_voice(g_app.current_idx);
        }
        else if (id == IDC_NAME_EDIT && code == EN_KILLFOCUS) {
            commit_controls_to_voice(g_app.current_idx);
        }
        else if (id == IDC_SPEED_RESET && g_app.current_idx >= 0) {
            g_app.voices[g_app.current_idx].speed = 1.0;
            load_voice_to_controls(g_app.current_idx);
        }
        else if (id == IDC_PITCH_RESET && g_app.current_idx >= 0) {
            g_app.voices[g_app.current_idx].pitch = 0.0;
            load_voice_to_controls(g_app.current_idx);
        }
        else if (id == IDC_INTONATION_RESET && g_app.current_idx >= 0) {
            g_app.voices[g_app.current_idx].intonation = 1.0;
            load_voice_to_controls(g_app.current_idx);
        }
        else if (id == IDC_VOLUME_RESET && g_app.current_idx >= 0) {
            g_app.voices[g_app.current_idx].volume = 1.0;
            load_voice_to_controls(g_app.current_idx);
        }
        else if (id == IDC_PLAY_BTN) {
            start_play_test();
        }
        else if (id == IDC_ADD_BTN) {
            wchar_t new_name[MAX_NAME_LEN];
            int i, dup = 0;
            if (g_app.voice_count >= MAX_VOICES) {
                MessageBoxW(hwnd, L"最大登録数に達しています。", L"新規追加", MB_ICONWARNING);
                return 0;
            }
            commit_controls_to_voice(g_app.current_idx);
            GetWindowTextW(g_app.hNameEdit, new_name, MAX_NAME_LEN);
            if (new_name[0] == L'\0') {
                swprintf(new_name, MAX_NAME_LEN, L"新キャラ_%d", g_app.voice_count + 1);
            }
            for (i = 0; i < g_app.voice_count; i++) {
                if (wcscmp(g_app.voices[i].name, new_name) == 0) {
                    dup = 1;
                    break;
                }
            }
            if (dup) {
                MessageBoxW(hwnd, L"同じ名前の音声がすでに存在します。人物名を変えてください。", L"重複", MB_ICONWARNING);
                return 0;
            }
            {
                VoiceEntry nv;
                memset(&nv, 0, sizeof(nv));
                wcscpy(nv.name, new_name);
                wcscpy(nv.model, g_speakers[0].model);
                wcscpy(nv.style, g_speakers[0].style);
                nv.speed = 1.0;
                nv.pitch = 0.0;
                nv.intonation = 1.0;
                nv.volume = 1.0;
                nv.matched_in_file = 0;
                g_app.voices[g_app.voice_count] = nv;
                g_app.current_idx = g_app.voice_count;
                g_app.voice_count++;
                rebuild_voice_listbox(g_app.current_idx);
                load_voice_to_controls(g_app.current_idx);
                set_status(L"新規音声を追加しました（「sys.c に保存」で反映）。");
            }
        }
        else if (id == IDC_DEL_BTN) {
            int i;
            if (g_app.current_idx < 0 || g_app.current_idx >= g_app.voice_count) return 0;
            {
                wchar_t ask[128];
                swprintf(ask, 128, L"「%s」を削除しますか？", g_app.voices[g_app.current_idx].name);
                if (MessageBoxW(hwnd, ask, L"削除確認", MB_YESNO | MB_ICONQUESTION) != IDYES) {
                    return 0;
                }
            }
            for (i = g_app.current_idx; i + 1 < g_app.voice_count; i++) {
                g_app.voices[i] = g_app.voices[i + 1];
            }
            g_app.voice_count--;
            if (g_app.current_idx >= g_app.voice_count) {
                g_app.current_idx = g_app.voice_count - 1;
            }
            rebuild_voice_listbox(g_app.current_idx);
            load_voice_to_controls(g_app.current_idx);
            set_status(L"削除しました（「sys.c に保存」で反映）。");
        }
        else if (id == IDC_RELOAD_BTN) {
            reload_from_sys_c();
        }
        else if (id == IDC_SAVE_BTN) {
            commit_controls_to_voice(g_app.current_idx);
            if (save_to_sys_c()) {
                set_status(L"sys.c に保存しました。");
            }
        }
        return 0;
    }

    case WM_APP_PLAY_DONE: {
        PlayJob* job = (PlayJob*)lParam;
        g_app.playing_thread_active = 0;
        EnableWindow(g_app.hPlayBtn, TRUE);
        if (wParam == 1) {
            set_status(L"テスト再生が完了しました。");
        }
        else {
            set_status(L"テスト再生エラー");
            if (job && job->error_msg[0] != L'\0') {
                MessageBoxW(hwnd, job->error_msg, L"テスト再生エラー", MB_ICONERROR);
            }
        }
        free(job);
        return 0;
    }

    case WM_DESTROY:
        free(g_app.raw_file_data);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, PWSTR lpCmdLine, int nCmdShow) {
    INITCOMMONCONTROLSEX icc;
    WNDCLASSW wc;
    HWND hwnd;
    MSG msg;

    (void)hPrevInstance;
    (void)nCmdShow;

    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_BAR_CLASSES;
    InitCommonControlsEx(&icc);

    if (lpCmdLine && lpCmdLine[0] != L'\0') {
        wcsncpy(g_app.sys_c_path, lpCmdLine, MAX_PATH - 1);
        g_app.sys_c_path[MAX_PATH - 1] = L'\0';
    }
    else {
        GetModuleFileNameW(NULL, g_app.sys_c_path, MAX_PATH);
        {
            wchar_t* slash = wcsrchr(g_app.sys_c_path, L'\\');
            if (slash) {
                wcscpy(slash + 1, L"sys.c");
            }
            else {
                wcscpy(g_app.sys_c_path, L"sys.c");
            }
        }
    }

    ZeroMemory(&wc, sizeof(wc));
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_3DFACE + 1);
    wc.lpszClassName = L"VoiceTunerCClass";
    RegisterClassW(&wc);

    hwnd = CreateWindowExW(0, wc.lpszClassName, L"register_named_voice_ex 音声調整ツール (C)",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        CW_USEDEFAULT, CW_USEDEFAULT, 812, 504,
        NULL, NULL, hInstance, NULL);
    if (!hwnd) return 1;

    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    return (int)msg.wParam;
}