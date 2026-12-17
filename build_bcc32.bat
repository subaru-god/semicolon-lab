@echo off
setlocal EnableExtensions
cd /d "%~dp0"

if not defined BCC32 (
	if exist "C:\borland\bcc55\Bin\bcc32.exe" (
		set "BCC32=C:\borland\bcc55\Bin\bcc32.exe"
	) else (
		set "BCC32=bcc32"
	)
)

:MENU
echo.
echo BCC32 build menu
echo 1. Compile selected C file(s) only
echo 2. Compile all C files only
echo 3. Link all existing object files
echo 4. Compile all C files and link
echo Q. Quit
set "CHOICE="
set /p "CHOICE=Select: "
if errorlevel 1 goto END

if "%CHOICE%"=="1" goto COMPILE_SELECTED
if "%CHOICE%"=="2" goto COMPILE_ALL
if "%CHOICE%"=="3" goto LINK_ALL
if "%CHOICE%"=="4" goto BUILD_ALL
if /i "%CHOICE%"=="Q" goto END
goto MENU

:COMPILE_SELECTED
set "SOURCES="
set /p "SOURCES=Enter C file(s), separated by spaces (for example: main.c sys.c): "
if not defined SOURCES goto MENU
set "FAILED=0"
for %%F in (%SOURCES%) do call :COMPILE_ONE "%%~F"
if "%FAILED%"=="1" (
	echo Compilation failed.
) else (
	echo Compilation completed.
)
goto PAUSE_MENU

:COMPILE_ALL
set "FAILED=0"
for %%F in (battle.c change.c main.c map.c quest.c shop.c story.c sys.c) do call :COMPILE_ONE "%%F"
if "%FAILED%"=="1" (
	echo Compilation failed.
	goto PAUSE_MENU
)
echo Compilation completed.
goto PAUSE_MENU

:BUILD_ALL
set "FAILED=0"
for %%F in (battle.c change.c main.c map.c quest.c shop.c story.c sys.c) do call :COMPILE_ONE "%%F"
if "%FAILED%"=="1" (
	echo Compilation failed. Linking was skipped.
	goto PAUSE_MENU
)
call :LINK_OBJECTS
goto PAUSE_MENU

:LINK_ALL
for %%F in (battle.obj change.obj main.obj map.obj quest.obj shop.obj story.obj sys.obj) do (
	if not exist "%%F" (
		echo Missing %%F. Compile the source files first.
		goto PAUSE_MENU
	)
)
call :LINK_OBJECTS
goto PAUSE_MENU

:COMPILE_ONE
set "SOURCE=%~1"
if /i not "%~x1"==".c" set "SOURCE=%~1.c"
if not exist "%SOURCE%" (
	echo Missing source file: %SOURCE%
	set "FAILED=1"
	exit /b 1
)
echo Compiling %SOURCE%...
"%BCC32%" -c -DINVALID_FILE_ATTRIBUTES=0xFFFFFFFF -I. "%SOURCE%"
if errorlevel 1 set "FAILED=1"
exit /b 0

:LINK_OBJECTS
echo Linking semicolon.exe...
"%BCC32%" -esemicolon.exe battle.obj change.obj main.obj map.obj quest.obj shop.obj story.obj sys.obj winmm.lib
if errorlevel 1 (
	echo Linking failed.
) else (
	echo Build completed: main.exe
)
exit /b 0

:PAUSE_MENU
pause
goto MENU

:END
endlocal
exit /b 0
