# semicolon-lab
created by semicolon-lab

## 自動単体テスト

`main.exe` にテストモードを指定すると、対話なしで各項目を検査できます。

```text
main.exe test battle
main.exe test battle:20
main.exe test level
main.exe test csv
main.exe test mp3
main.exe test map
main.exe test battle level csv mp3 map
main.exe test all
main.exe all
main.exe battle:20
main.exe help
```

`battle[:enemy_id]` は敵CSVデータを検査します。`level` はレベルアップ計算を検査し、`csv` はゲームで使用する全CSVファイルを検査します。`mp3` はゲームで使用するMP3ファイルを検査します。`map` はゲームで使用するマップファイルを検査します。

各テストは開始・成功・失敗・集計を詳細にコンソールへ出力します。また、同じ詳細ログを `test.log` に追記します。

成功時は終了コード `0`、失敗時は終了コード `1` を返します。
