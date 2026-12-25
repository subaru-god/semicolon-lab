#include "header.h"

/* heder.h で宣言されているのでコメントアウトして動作確認
extern char name[];
extern char call_name[];
extern char user_select;
extern int level_of_story;
extern int money;
extern int result;
extern int ap;
extern int sum_ap;
extern int player_max_hp;
extern int player_rest_hp;
extern int can_item[];
extern int can_weapon[];
extern int can_magics[];
extern int cache;
extern int cache2;
extern int cache3[];
extern char cache_str[];
extern void play_bgm(const char* filename);
extern void stop_bgm(void);
extern int battle(int e_id);
extern void change(int weapon_id);
extern int item_shop(int first_id, ...);
extern int weapon_shop(int first_id, ...);
extern int all_shop(int first_id, ...);
extern void start_map_mode(const char* filename, int spawn_id, int has_enemy,
...);
*/

void set_up(void) {
    cls();
    play_bgm("set_up.mp3");
    echof("【Re:魔王討伐は簡単だった ～そんなことはない！～ 】へようこそ！（進むにはEnterキーを押してください）");
    echof("\nまずは名前を決めます。");

    do {
        printf("名前を入力してください：");
        scanf(" %1000s", name);
        wait_for_input_line();
        echof_skip("%s", name, -1);
        echof_skip("でよろしいですね？", -1);
        printf("y/n：");
        scanf(" %c", &user_select);
        wait_for_input_line();
    } while (user_select != 'y');

    echof("\n\n次に呼ばれ方を決めます。\n");
    do {
        printf("何て呼べばいいですか：");
        scanf(" %s", call_name);
        wait_for_input_line();
        echof_skip("%s", call_name, -1);
        echof_skip("でよろしいですね？", -1);
        printf("y/n：");
        scanf(" %c", &user_select);
        wait_for_input_line();
    } while (user_select != 'y');

    echof("\n\n最後に難易度を決めます\n");
    do {
        do {
            printf("難易度を1～3で選択してください（1がEasy,"
                   "3がHardモードです）：");
            scanf(" %1d", &level_of_story);
            wait_for_input_line();
        } while (level_of_story < 1 || level_of_story > 3);

        echof_skip("%d", level_of_story, -1);
        echof_skip("でよろしいですね？", -1);
        printf("y/n：");
        scanf(" %c", &user_select);
        wait_for_input_line();
    } while (user_select != 'y');
}

void prologue(void) {
    cls();
    echof("この世界では魔王がいて世界を危険に脅かしている。\n");
    echof("そんな中で主人公の父親の勇者は魔王討伐に向けて旅立ったがもう何年も帰"
                                "ってこない\n");
    echof("そんな中、勇者の息子として期待されて魔王討伐へ旅立つのであった…\n");
    cls();

    do {
        echof_voice_parts("母", 6, "「", call_name, "、", call_name, "　目覚めて…」", "\n");
        printf("起きる(y) / 寝る(n)：");
        scanf(" %c", &user_select);
        wait_for_input_line();
    } while (user_select != 'y' && user_select != 'Y');

    echof_voice("母", "「明日は魔王討伐に旅立つのでしょ？」\n");
    echof_voice("母", "「お母さん、あなたが心配なの…」\n");
    echof_voice("母", "「だから、あなたと戦うわ！！」\n");
    ap = 20;
    sum_ap = ap;
    player_max_hp = 100;
    player_rest_hp = player_max_hp;
    stop_bgm();
    play_bgm("battle.mp3");
    result = battle_boss(20);
    stop_bgm();
    play_bgm("set_up.mp3");

    if (result == 1) {
        echof_voice("母", "「お母さんももう衰えたわね。これで安心して送り出せるわ。明日は早"
                          "いからもう寝なさい。」\n");
    } else {
        echof_voice("母", "「私も勇者と結婚したほど強いってものよ。あなたもすぐ強くなれるわ"
                          "。\n寝る子は育つ！明日は早いからもう寝なさい」\n");
    }

    do {
        printf("寝ますか？y/n：");
        scanf(" %c", &user_select);
        wait_for_input_line();
    } while (user_select != 'y' && user_select != 'Y');
}

int story_1(void) {
    cls();
    echof_voice_parts("母", 2, "おはよう！", call_name);
    echof_voice("母", "「ついに旅立つ日が来たわね。これはこの村の人全員からの気持ちよ。」");
    play_se("get_item.mp3");
    echof_voice_parts("ナレーション", 3, "\n", "300G", "を受け取りました");
    money += 300;
    echof("G(ゴールド)はお金です。世界中のあらゆる場所で使えます。");
    play_se("get_item.mp3");
    echof_voice_parts("ナレーション", 3, "\n", "木の棒", "を受け取りました。");
    can_weapon[1] = 1;
    echof("木の棒は装備品です。");
    do {
        echof_voice("母", "「木の棒を装備してごらん？」");
        change(0);
    }while (current_weapon_id != 1);
    play_se("get_item.mp3");
    echof_voice_parts("ナレーション", 2, "お母さんのお守り", "を受け取りました");
    echof_voice("母", "\nただのお守りだけどきっとあなたを守ってくれるはずよ。");
    echof_voice("母", "\n肌身離さず持っていなさい。");
    play_se("get_item.mp3");
    echof_voice_parts("ナレーション", 3, "\n\n", "アイスの魔導書", "を受け取りました。");
    can_magics[1] = 1;
    echof("2.魔法 ＞1.アイス を選択して使えます。早速使ってみましょう");
    play_bgm("battle.mp3");
    battle(20);
    echof("使い方がわかったので町へ出てみてみましょう");
    echof("サイショー村から出発し、次の街セカンドラを目指そう！");
    enter_map_by_name(MAP_FIRST_TOWN, 0);
    return 0;
}

int debug(void) {
    int i, j;
    echof("ここからは開発者モードです。");
    echof("\nデバッグモードが不要な場合はゲーム実行時に引数を与えないでください"
                                "。");
    money = 10000000;
    item_shop(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, -1);
    weapon_shop(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, -1);
    all_shop(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, -1, 1, 2, 3, 4, 5, 6, 7, 8, 9, -1);

    player_max_hp = 10000;
    player_rest_hp = player_max_hp;
    for (i = 1; i < 18; i++)
        can_weapon[i] = 1;
    for (i = 1; i < 40; i++)
        can_magics[i] = 1;
    for (i = 1; i < 16; i++)
        can_item[i] = 20;

    echof("開発者モードにつき全ての武器、魔法、アイテムを所持しました。");
    for (;;) {
        printf("敵IDを入力してください、終了するには0を入力してください。：");
        scanf("%d", &i);
        if (i == 0)
            break;
        play_bgm("battle.mp3");
        wait_for_input_line();
        battle(i);
    }

    echof("マップのデバッグを行います。\n\n");
    while (1) {
        printf("マップファイル名を入力してください、終了するにはexitを入力して"
               "ください。：");
        scanf(" %255s", cache_str);
        if (cache_str[0] == '\0')
            continue;
        if (strcmp(cache_str, "exit") == 0)
            break;

        while (1) {
            printf("敵の有無を選択してください（0:敵なし、1:敵あり）：");
            scanf("%d", &cache);
            wait_for_input_line();
            if (cache == 0 || cache == 1)
                break;
        }

        if (cache == 1) {
            i = 0;
            memset(cache3, 0, sizeof(cache3));
            while (1) {
                printf("現在登録中のID：");
                for (j = 0; j < i; j++)
                    printf("%d ", cache3[j]);
                printf("\n");

                printf("敵IDを入力してください（終了するには-1を入力）：");
                if (scanf(" %d", &cache3[i]) != 1) {
                    wait_for_input_line();
                    continue;
                }
                wait_for_input_line();

                if (cache3[i] == -1)
                    break;
                if (i < 64)
                    i++;
                else {
                    printf("これ以上登録できません。\n");
                    break;
                }
            }
            start_map_mode(cache_str, 0, 1, cache3[0], cache3[1], cache3[2], cache3[3], cache3[4], cache3[5], cache3[6],
                           cache3[7], cache3[8], cache3[9], -1, 0.05);
        } else {
            start_map_mode(cache_str, 0, 0);
        }
    }
    return 0;
}

void play_happy_ending(void) {
    cls();
    stop_bgm();
    play_bgm("set_up.mp3");
    echof("========================================\n");
    echof("聖剣がまばゆい光を放つ！！\n");
    echof_voice_parts("ナレーション", 3, "勇者", name, "は聖剣を使って、父親と魔王を引き離した！\n");
    echof("魔王の魂は霧散し、父親は正気を取り戻した！\n");
    echof_voice_parts("父", 3, "父親「……すまなかったな、", call_name, "。お前のおかげで目が覚めたよ。」\n");
    echof_voice("父", "父親「立派な勇者になったな……さあ、一緒に家に帰ろう。」\n");
    echof("こうして勇者は父親とともにサイショー村へ帰還した。\n");
    echof("世界にはひとまずの平和が訪れ、ハッピーエンドを迎えた！\n");
    echof("========================================\n");
    echof("\n……しかし、魔王城の一角から、\n転移魔法と思われる文様が書かれた部屋"
                                "が見つかったという。（第六章へ）\n");
    cls();
}

void play_true_ending(void) {
    cls();
    stop_bgm();
    play_bgm("set_up.mp3");
    echof("========================================\n");
    echof("           ★ TRUE ENDING ★\n");
    echof("========================================\n");
    echof("死神討伐は果たされた、魔王も消えた、彼の勇者としての宿命は今、終わっ"
                                "たのだ\n");
    echof("彼のおかげでこの世界に平和が戻り、人類は発展していくだろう\n");
    echof("その過程でこの物語はいずれ風化し、忘れ去られてしまうかもしれない。\n");
    echof("しかし、勇者の意思が消えたわけではない！\n");
    echof("この意思は、いつか必ず後世の人類に引き継がれ、\n");
    echof("世界の危機に立ち向かうだろう！\n\n");
    echof("to be continued…\n");
    echof("========================================\n");
    cls();
}
