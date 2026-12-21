@echo off
setlocal enabledelayedexpansion

REM OpenRouter APIキーが未設定の場合はここで指定してください（環境変数にある場合は不要）
if "%OPENROUTER_API_KEY%"=="" (
    REM set "OPENROUTER_API_KEY=sk-or-v1-xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx"
)

:menu
cls
echo ==================================================
echo   aider モデル選択ランチャー (OpenRouter)
echo ==================================================
echo   [1] Flint 1.1 (free)        - コーディング・ツール呼び出し特化
echo   [2] GLM 5.3 (free)          - 1Mコンテキスト・大規模推論
echo   [3] Nemotron 3 Ultra (free) - 1Mコンテキスト・複雑な設計/計画
echo   [4] Nemotron 3.5 Lightning  - 高速・軽量エージェント向け
echo   [5] 自動で選択     　 　　 - openrouterが自動で無料のAIを負荷がかかっていないものから選ぶ
echo   [6] その他（手動でモデル名を入力）
echo   [0] 終了
echo ==================================================
set /p choice="番号を入力してください [1-5, 0]: "

if "%choice%"=="1" set "MODEL=openrouter/recursive/flint-1.1:free"
if "%choice%"=="2" set "MODEL=openrouter/z-ai/glm-5.3:free"
if "%choice%"=="3" set "MODEL=openrouter/nvidia/nemotron-3-ultra:free"
if "%choice%"=="4" set "MODEL=openrouter/nvidia/nemotron-3.5-lightning:free"
if "%choice%"=="5" set "MODEL=openrouter/openrouter/free"
if "%choice%"=="6" goto custom_model
if "%choice%"=="0" exit /b 0

if not defined MODEL (
    echo 無効な入力です。もう一度選択してください。
    timeout /t 2 > nul
    goto menu
)

goto launch

:custom_model
set /p custom_id="OpenRouterのモデルIDを入力（例: recursive/flint-latest:free）: "
if "%custom_id%"=="" goto menu
set "MODEL=openrouter/%custom_id%"

:launch
echo.
echo 起動中: aider --model %MODEL% --encoding cp932
echo --------------------------------------------------
aider --model "%MODEL%" --encoding cp932
set "EXIT_CODE=%ERRORLEVEL%"

echo.
echo aider が終了しました（終了コード: %EXIT_CODE%）
pause
exit /b %EXIT_CODE%