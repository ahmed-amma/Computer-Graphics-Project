@echo off
REM --- MinGW-w64 (gcc) ---
where gcc >nul 2>nul
if %errorlevel%==0 (
  gcc rushorder.c -o rushorder.exe -O2 -mwindows -lopengl32 -lgdi32 -luser32
  goto done
)
REM --- MSVC (run from a "Developer Command Prompt") ---
where cl >nul 2>nul
if %errorlevel%==0 (
  cl /O2 rushorder.c user32.lib gdi32.lib opengl32.lib /link /SUBSYSTEM:WINDOWS
  goto done
)
echo No compiler found. Install MinGW-w64 (e.g. via MSYS2) or Visual Studio Build Tools.
:done
