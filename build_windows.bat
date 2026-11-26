@echo off
REM Rebuild every C++ phase with MinGW g++ into bin\ and run the system tests.
cd /d "%~dp0"
where g++ >nul 2>nul || (
  echo g++ was not found. Ready-built programs are already in bin\
  pause
  exit /b 1
)
if not exist bin mkdir bin
for %%f in (src\*.cpp) do (
  echo Building %%~nf ...
  g++ -std=c++17 -O2 -Wall -Wextra -static -Iinclude "%%f" -o "bin\%%~nf.exe" || goto :fail
)
g++ -std=c++17 -O2 -Wall -Wextra -static tests\phase10_system_tests.cpp -o bin\phase10_system_tests.exe || goto :fail
g++ -std=c++17 -O2 -Wall -Wextra -static -Iinclude tests\pipeline_tests.cpp -o bin\pipeline_tests.exe || goto :fail
copy /Y bin\phase9_dashboard.exe phase9_dashboard.exe >nul
echo.
bin\phase10_system_tests.exe
bin\pipeline_tests.exe
echo.
bin\phase9_dashboard.exe
pause
exit /b 0
:fail
echo Build failed.
pause
exit /b 1
