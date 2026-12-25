@echo off
setlocal EnableExtensions EnableDelayedExpansion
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
set /p "SOURCES=Enter C file(s), separated by spaces (for example: main.c sys.c save.c): "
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
call :COMPILE_ALL_SOURCES
if "%FAILED%"=="1" (
	echo Compilation failed.
	goto PAUSE_MENU
)
echo Compilation completed.
goto PAUSE_MENU

:BUILD_ALL
call :COMPILE_ALL_SOURCES
if "%FAILED%"=="1" (
	echo Compilation failed. Linking was skipped.
	goto PAUSE_MENU
)
call :LINK_OBJECTS
goto PAUSE_MENU

:LINK_ALL
call :LINK_OBJECTS
goto PAUSE_MENU

:COMPILE_ALL_SOURCES
set "FAILED=0"
set "FOUND_C=0"
for %%F in (*.c) do (
	set "FOUND_C=1"
	call :COMPILE_ONE "%%~fF"
)
if "%FOUND_C%"=="0" (
	echo No .c files found in root directory.
	set "FAILED=1"
)
exit /b 0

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
set "OBJ_LIST="
set "OBJ_COUNT=0"
for %%F in (*.obj) do (
	set /a OBJ_COUNT+=1
	set "OBJ_LIST=!OBJ_LIST! "%%~fF""
)
if "%OBJ_COUNT%"=="0" (
	echo No .obj files found in root directory. Compile the source files first.
	exit /b 1
)
echo Linking main.exe (%OBJ_COUNT% object file(s^)^)...
"%BCC32%" -emain.exe!OBJ_LIST! winmm.lib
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