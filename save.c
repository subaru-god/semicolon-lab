#include "header.h"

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

static int write_int_array(FILE* fp, const int values[], size_t count) {
    size_t i;
    for (i = 0; i < count; i++) {
        if (fprintf(fp, "%d%c", values[i], i + 1 == count ? '\n' : ' ') < 0) {
            return -1;
        }
    }
    return 0;
}

static int read_int_array(FILE* fp, int values[], size_t count) {
    char first_value[16];
    char extra_character;
    int first_integer;
    size_t i;

    if (count == 0) {
        return 0;
    }
    if (fscanf(fp, "%15s", first_value) != 1) {
        return -1;
    }
    if (strcmp(first_value, "ALL") == 0) {
        for (i = 0; i < count; i++) {
            values[i] = 1;
        }
        return 0;
    }
    if (sscanf(first_value, "%d%c", &first_integer, &extra_character) != 1) {
        return -1;
    }
    values[0] = first_integer;
    for (i = 1; i < count; i++) {
        if (fscanf(fp, "%d", &values[i]) != 1) {
            return -1;
        }
    }
    return 0;
}

static int ensure_save_directory(void) {
#ifdef _WIN32
    if (GetFileAttributesA("save_data") == (DWORD)-1) {
        if (create_save_directory("save_data") != 0 && errno != EEXIST) {
            log_error("SAVE", "failed to create save_data directory (errno=%d)", errno);
            return -1;
        }
    }
#else
    if (create_save_directory("save_data") != 0 && errno != EEXIST) {
        log_error("SAVE", "failed to create save_data directory (errno=%d)", errno);
        return -1;
    }
#endif
    return 0;
}

static int save_file_exists(const char* path) {
#ifdef _WIN32
    return GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES;
#else
    struct stat file_info;
    return stat(path, &file_info) == 0;
#endif
}

static int save_to_file(const char* path, int is_open_map, const char* map_name) {
    FILE* fp;
    int map_x = 0;
    int map_y = 0;

    if (is_open_map == 1 && map_name != NULL && map_name[0] != '\0' && get_current_map_position(&map_x, &map_y) != 0) {
        log_error("SAVE", "failed to get current map position");
        return -1;
    }

    fp = fopen(path, "w");
    if (fp == NULL) {
        return -1;
    }

    // 保存処理
    fputs_string(name, fp);
    fputs_string(call_name, fp);
    fprintf(fp, "%d\n", level_of_story);
    fprintf(fp, "%d\n", player_exp);
    fprintf(fp, "%d\n", player_level);
    fprintf(fp, "%d\n", money);
    fprintf(fp, "%d\n", player_max_hp);
    fprintf(fp, "%d\n", player_rest_hp);
    fprintf(fp, "%d\n", player_max_mp);
    fprintf(fp, "%d\n", player_rest_mp);
    fprintf(fp, "%d\n", ap);
    fprintf(fp, "%d\n", sum_ap);
    fprintf(fp, "%d\n", m_ap);
    fprintf(fp, "%d\n", m_sum_ap);
    fprintf(fp, "%d\n", current_weapon_id);
    if (write_int_array(fp, can_magics, SAVE_ARRAY_SIZE) != 0 ||
        write_int_array(fp, can_weapon, SAVE_ARRAY_SIZE) != 0 || write_int_array(fp, can_item, SAVE_ARRAY_SIZE) != 0) {
        fclose(fp);
        return -1;
    }
    fprintf(fp, "%d\n", story_progress[0]);

    if (is_open_map == 1 && map_name != NULL && map_name[0] != '\0') {
        fprintf(fp, "%d\n", is_open_map);
        fputs_string((char*)map_name, fp);
        fprintf(fp, "%d %d\n", map_x, map_y);
    }
    else {
        fprintf(fp, "0\n");
    }

    fprintf(fp, "STORY_PROGRESS_EXT\n");
    if (write_int_array(fp, story_progress, 100) != 0 || write_int_array(fp, quest_status, 100) != 0 ||
        write_int_array(fp, quest_kill_count, 100) != 0) {
        fclose(fp);
        return -1;
    }

    fclose(fp);
    return 0;
}

int save(int is_open_map, char map_name[]) {
    char str[100];
    char path[256];
    int path_length;
    time_t timestamp = time(NULL);
    struct tm* local_time = localtime(&timestamp);
    if (local_time == NULL || strftime(str, sizeof(str), "%Y.%m.%d.%H.%M.%S.log", local_time) == 0) {
        return -1;
    }
    if (ensure_save_directory() != 0) {
        return -1;
    }
    path_length = snprintf(path, sizeof(path), "save_data%s%s", SAVE_DIRECTORY_SEPARATOR, str);
    if (path_length < 0 || (size_t)path_length >= sizeof(path)) {
        return -1;
    }
    return save_to_file(path, is_open_map, map_name);
}

static int compare_strings_asc(const void* a, const void* b) {
    const char* sa = *(const char* const*)a;
    const char* sb = *(const char* const*)b;
    return strcmp(sa, sb);
}

static void cleanup_old_autosaves(int max_keep) {
    char** filenames = NULL;
    size_t count = 0;
    size_t capacity = 0;
    size_t i;

#ifdef _WIN32
    WIN32_FIND_DATAA find_data;
    HANDLE search_handle = FindFirstFileA("save_data\\autosave_*.log", &find_data);
    if (search_handle != INVALID_HANDLE_VALUE) {
        do {
            if (!(find_data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
                size_t len = strlen(find_data.cFileName) + 1;
                if (count == capacity) {
                    size_t new_cap = capacity == 0 ? 16 : capacity * 2;
                    char** tmp = (char**)realloc(filenames, new_cap * sizeof(*filenames));
                    if (!tmp)
                        break;
                    filenames = tmp;
                    capacity = new_cap;
                }
                filenames[count] = (char*)malloc(len);
                if (filenames[count]) {
                    memcpy(filenames[count], find_data.cFileName, len);
                    count++;
                }
            }
        } while (FindNextFileA(search_handle, &find_data));
        FindClose(search_handle);
    }
#else
    DIR* directory = opendir("save_data");
    if (directory != NULL) {
        struct dirent* entry;
        while ((entry = readdir(directory)) != NULL) {
            if (strncmp(entry->d_name, "autosave_", 9) == 0) {
                size_t nlen = strlen(entry->d_name);
                if (nlen >= 4 && strcmp(entry->d_name + nlen - 4, ".log") == 0) {
                    if (count == capacity) {
                        size_t new_cap = capacity == 0 ? 16 : capacity * 2;
                        char** tmp = (char**)realloc(filenames, new_cap * sizeof(*filenames));
                        if (!tmp)
                            break;
                        filenames = tmp;
                        capacity = new_cap;
                    }
                    filenames[count] = (char*)malloc(nlen + 1);
                    if (filenames[count]) {
                        memcpy(filenames[count], entry->d_name, nlen + 1);
                        count++;
                    }
                }
            }
        }
        closedir(directory);
    }
#endif

    if ((int)count > max_keep) {
        qsort(filenames, count, sizeof(*filenames), compare_strings_asc);
        for (i = 0; i < count - (size_t)max_keep; i++) {
            char del_path[256];
            snprintf(del_path, sizeof(del_path), "save_data%s%s", SAVE_DIRECTORY_SEPARATOR, filenames[i]);
            remove(del_path);
        }
    }
    for (i = 0; i < count; i++) {
        free(filenames[i]);
    }
    free(filenames);
}

int auto_save(int is_open_map, const char* map_name) {
    char str[100];
    char path[256];
    int path_length;
    int seq = 0;
    time_t timestamp;
    struct tm* local_time;

    if (automatic_test_mode)
        return 0;
    if (ensure_save_directory() != 0)
        return -1;

    timestamp = time(NULL);
    local_time = localtime(&timestamp);
    if (local_time == NULL || strftime(str, sizeof(str), "%Y.%m.%d.%H.%M.%S", local_time) == 0) {
        return -1;
    }

    for (seq = 0; seq < 100; seq++) {
        if (seq == 0) {
            path_length = snprintf(path, sizeof(path), "save_data%sautosave_%s.log", SAVE_DIRECTORY_SEPARATOR, str);
        }
        else {
            path_length =
                snprintf(path, sizeof(path), "save_data%sautosave_%s_%02d.log", SAVE_DIRECTORY_SEPARATOR, str, seq);
        }
        if (path_length < 0 || (size_t)path_length >= sizeof(path)) {
            return -1;
        }
        if (!save_file_exists(path)) {
            break;
        }
    }

    if (save_to_file(path, is_open_map, map_name) != 0) {
        return -1;
    }

    cleanup_old_autosaves(5);
    return 0;
}

static int append_save_filename(char*** filenames, size_t* count, size_t* capacity, const char* filename) {
    char** resized_filenames;
    char* filename_copy;
    size_t filename_length = strlen(filename) + 1;

    if (*count == *capacity) {
        size_t new_capacity = *capacity == 0 ? 16 : *capacity * 2;
        resized_filenames = (char**)realloc(*filenames, new_capacity * sizeof(**filenames));
        if (resized_filenames == NULL) {
            return -1;
        }
        *filenames = resized_filenames;
        *capacity = new_capacity;
    }

    filename_copy = (char*)malloc(filename_length);
    if (filename_copy == NULL) {
        return -1;
    }
    memcpy(filename_copy, filename, filename_length);
    (*filenames)[(*count)++] = filename_copy;
    return 0;
}

static int collect_save_filenames(char*** filenames, size_t* count) {
    size_t capacity = 0;
    *filenames = NULL;
    *count = 0;

#ifdef _WIN32
    {
        WIN32_FIND_DATAA find_data;
        HANDLE search_handle;
        char search_path[256];
        int path_length = snprintf(search_path, sizeof(search_path), "save_data%s*.log", SAVE_DIRECTORY_SEPARATOR);

        if (path_length < 0 || (size_t)path_length >= sizeof(search_path)) {
            return -1;
        }
        search_handle = FindFirstFileA(search_path, &find_data);
        if (search_handle == INVALID_HANDLE_VALUE) {
            return GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND ? 0 : -1;
        }
        do {
            if ((find_data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 &&
                append_save_filename(filenames, count, &capacity, find_data.cFileName) != 0) {
                FindClose(search_handle);
                return -1;
            }
        } while (FindNextFileA(search_handle, &find_data));
        FindClose(search_handle);
    }
#else
    {
        DIR* directory = opendir("save_data");
        struct dirent* entry;

        if (directory == NULL) {
            return errno == ENOENT ? 0 : -1;
        }
        while ((entry = readdir(directory)) != NULL) {
            size_t name_length = strlen(entry->d_name);
            if (name_length >= 4 && strcmp(entry->d_name + name_length - 4, ".log") == 0 &&
                append_save_filename(filenames, count, &capacity, entry->d_name) != 0) {
                closedir(directory);
                return -1;
            }
        }
        closedir(directory);
    }
#endif
    return 0;
}

static void free_save_filenames(char** filenames, size_t count) {
    size_t i;
    for (i = 0; i < count; i++) {
        free(filenames[i]);
    }
    free(filenames);
}

int load_with_map(char* out_map_name, size_t map_name_size, int* out_is_open_map, int* out_map_x, int* out_map_y) {
    char** filenames;
    char path[256];
    int path_length;
    size_t file_count;
    size_t i;
    unsigned int selection;
    FILE* fp;
    int is_open_map = 0;
    char map_name[128] = "";
    int map_x = 0;
    int map_y = 0;
    char ext_marker[64] = "";

    if (out_map_name != NULL && map_name_size > 0)
        out_map_name[0] = '\0';
    if (out_is_open_map != NULL)
        *out_is_open_map = 0;
    if (out_map_x != NULL)
        *out_map_x = 0;
    if (out_map_y != NULL)
        *out_map_y = 0;

    if (collect_save_filenames(&filenames, &file_count) != 0) {
        log_error("SAVE", "failed to list save files");
        free_save_filenames(filenames, file_count);
        return -1;
    }
    if (file_count == 0) {
        echof_skip("セーブファイルがありません。\n");
        free_save_filenames(filenames, file_count);
        return -1;
    }

    echof_skip("読み込むセーブファイルを選択してください:\n");
    for (i = 0; i < file_count; i++) {
        printf("%lu: %s\n", (unsigned long)(i + 1), filenames[i]);
    }
    echof_skip("番号を入力してください: ");
    if (scanf("%u", &selection) != 1 || selection == 0 || selection > file_count) {
        wait_for_input_line();
        free_save_filenames(filenames, file_count);
        return -1;
    }
    wait_for_input_line();

    path_length = snprintf(path, sizeof(path), "save_data%s%s", SAVE_DIRECTORY_SEPARATOR, filenames[selection - 1]);
    free_save_filenames(filenames, file_count);
    if (path_length < 0 || (size_t)path_length >= sizeof(path)) {
        return -1;
    }
    fp = fopen(path, "r");
    if (fp == NULL) {
        return -1;
    }
    // 読み込み処理
    fgets(name, sizeof(name), fp);
    name[strcspn(name, "\r\n")] = '\0';
    fgets(call_name, sizeof(call_name), fp);
    call_name[strcspn(call_name, "\r\n")] = '\0';
    fscanf(fp, "%d", &level_of_story);
    fscanf(fp, "%d", &player_exp);
    fscanf(fp, "%d", &player_level);
    fscanf(fp, "%d", &money);
    fscanf(fp, "%d", &player_max_hp);
    fscanf(fp, "%d", &player_rest_hp);
    fscanf(fp, "%d", &player_max_mp);
    fscanf(fp, "%d", &player_rest_mp);
    fscanf(fp, "%d", &ap);
    fscanf(fp, "%d", &sum_ap);
    fscanf(fp, "%d", &m_ap);
    fscanf(fp, "%d", &m_sum_ap);
    fscanf(fp, "%d", &current_weapon_id);
    if (read_int_array(fp, can_magics, SAVE_ARRAY_SIZE) != 0 || read_int_array(fp, can_weapon, SAVE_ARRAY_SIZE) != 0 ||
        read_int_array(fp, can_item, SAVE_ARRAY_SIZE) != 0) {
        fclose(fp);
        return -1;
    }
    fscanf(fp, "%d", &story_progress[0]);

    if (fscanf(fp, "%d", &is_open_map) == 1 && is_open_map == 1) {
        fscanf(fp, " ");
        if (fgets(map_name, sizeof(map_name), fp) != NULL) {
            map_name[strcspn(map_name, "\r\n")] = '\0';
        }
        if (fscanf(fp, "%d%d", &map_x, &map_y) != 2) {
            map_x = -1;
            map_y = -1;
        }
        if (out_map_name != NULL && map_name_size > 0) {
            strncpy(out_map_name, map_name, map_name_size - 1);
            out_map_name[map_name_size - 1] = '\0';
        }
        if (out_map_x != NULL)
            *out_map_x = map_x;
        if (out_map_y != NULL)
            *out_map_y = map_y;
    }
    if (out_is_open_map != NULL)
        *out_is_open_map = is_open_map;

    if (fscanf(fp, "%63s", ext_marker) == 1 && strcmp(ext_marker, "STORY_PROGRESS_EXT") == 0) {
        read_int_array(fp, story_progress, 100);
        read_int_array(fp, quest_status, 100);
        read_int_array(fp, quest_kill_count, 100);
    }

    fclose(fp);

    {
        char confirm = 'n';
        printf("\n==================================================\n");
        printf("  勇者: %s (%s)   Lv.%d   EXP: %d\n", name, call_name, player_level, player_exp);
        printf("  HP: %d / %d   MP: %d / %d   攻撃力: %d\n", player_rest_hp, player_max_hp, player_rest_mp,
            player_max_mp, sum_ap);
        printf("  所持金: %d G   難易度: %d\n", money, level_of_story);
        if (is_open_map == 1 && map_name[0] != '\0') {
            get_map_display_name(map_name, map_name, sizeof(map_name));
            printf("  現在地: %s\n", map_name);
        }
        printf("==================================================\n");
        do {
            printf("このデータをロードしますか？ (y/n): ");
            if (scanf(" %c", &confirm) != 1) {
                wait_for_input_line();
                confirm = 'n';
            }
            else {
                wait_for_input_line();
            }
        } while (confirm != 'y' && confirm != 'Y' && confirm != 'n' && confirm != 'N');

        if (confirm != 'y' && confirm != 'Y') {
            return -1;
        }
    }
    return 0;
}

int load(void) {
    return load_with_map(NULL, 0, NULL, NULL, NULL);
}