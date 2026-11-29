@echo off
setlocal
set SRC=src\main.c src\mindmap.c src\render.c
set LIBS=-lgdiplus -lgdi32 -luser32 -lcomdlg32 -limm32
if not exist bin mkdir bin

where gcc >nul 2>nul
if errorlevel 1 (
    if exist "%~dp0.tools\w64devkit\w64devkit\bin\gcc.exe" (
        set "PATH=%~dp0.tools\w64devkit\w64devkit\bin;%PATH%"
    ) else (
        echo [MindMap] gcc not found. Install MinGW-w64 or extract w64devkit to .tools\w64devkit
        exit /b 1
    )
)

if /I "%1"=="debug" (
    echo [MindMap] debug build ...
    gcc -g -std=gnu99 -Wall -Wextra -mconsole -o bin\MindMap-debug.exe %SRC% %LIBS%
) else (
    echo [MindMap] release build ...
    gcc -O2 -std=gnu99 -Wall -Wextra -mwindows -o bin\MindMap.exe %SRC% %LIBS%
)
if errorlevel 1 (
    echo [MindMap] build FAILED
    exit /b 1
)
echo [MindMap] build OK -^> bin\MindMap.exe
