@echo off
chcp 65001 >nul
setlocal EnableExtensions
cd /d "%~dp0"

rem ================== НАСТРОЙКИ СЕРВЕРА ==================
set "SERVER_NAME=GTA3MP Server"
set "PORT=7777"
set "MAX_PLAYERS=32"
rem 1 = добавить тестового бота TestBot (бегает вокруг первого игрока)
set "BOT=0"
rem 1 = автоматически открыть порт на роутере (UPnP)
set "UPNP=1"
rem Постоянный адрес для всех игроков (см. README.txt): ссылка обновления DuckDNS, например
rem http://www.duckdns.org/update?domains=gta3mp-rommy^&token=ВАШ-ТОКЕН^&ip=
set "DDNS_URL="
rem ========================================================

title GTA3MP Server - UDP %PORT%

if not exist "gta3mp-server.exe" (
    echo [!] Не найден gta3mp-server.exe рядом с этим файлом.
    pause
    exit /b 1
)

rem --- правило брандмауэра Windows (один раз, нужен запрос администратора) ---
netsh advfirewall firewall show rule name="GTA3MP Server UDP %PORT%" >nul 2>&1
if errorlevel 1 (
    echo Добавляю правило брандмауэра для UDP %PORT%...
    net session >nul 2>&1
    if errorlevel 1 (
        powershell -NoProfile -Command "Start-Process -Verb RunAs -Wait -WindowStyle Hidden netsh -ArgumentList 'advfirewall firewall add rule name=\"GTA3MP Server UDP %PORT%\" dir=in action=allow protocol=UDP localport=%PORT%'" >nul 2>&1
    ) else (
        netsh advfirewall firewall add rule name="GTA3MP Server UDP %PORT%" dir=in action=allow protocol=UDP localport=%PORT% >nul
    )
    netsh advfirewall firewall show rule name="GTA3MP Server UDP %PORT%" >nul 2>&1
    if errorlevel 1 (
        echo [!] Правило не добавлено. Если Windows спросит про доступ к сети - нажмите "Разрешить".
    ) else (
        echo Правило брандмауэра добавлено.
    )
)

set "ARGS=-p %PORT% -n "%SERVER_NAME%" -m %MAX_PLAYERS%"
if "%BOT%"=="1" set "ARGS=%ARGS% -bot"
if "%UPNP%"=="1" set "ARGS=%ARGS% -upnp"
if not "%DDNS_URL%"=="" set ARGS=%ARGS% -ddns "%DDNS_URL%"

rem --- background mode (autostart): no window, log to server.log, restart always ---
if /i "%~1"=="background" goto background

:run
gta3mp-server.exe %ARGS%
if "%ERRORLEVEL%"=="0" goto end
echo.
echo [!] Сервер остановился с ошибкой (код %ERRORLEVEL%). Перезапуск через 5 секунд...
echo     Закройте окно, чтобы не перезапускать.
timeout /t 5 /nobreak >nul
goto run

:end
echo.
echo Сервер остановлен.
pause
exit /b 0

:background
:bgloop
echo ===== %DATE% %TIME% start >> server.log
gta3mp-server.exe %ARGS% -noip < nul >> server.log 2>&1
echo ===== %DATE% %TIME% stopped, code %ERRORLEVEL%, restart in 5 s >> server.log
timeout /t 5 /nobreak >nul
goto bgloop
