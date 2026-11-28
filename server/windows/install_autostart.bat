@echo off
chcp 65001 >nul
cd /d "%~dp0"
rem GTA3MP: the server starts with Windows (at logon), runs hidden in the background,
rem restarts itself if it stops, and the laptop does not fall asleep while on the charger.

net session >nul 2>&1
if errorlevel 1 (
    echo Нужны права администратора - сейчас Windows спросит разрешение...
    powershell -NoProfile -Command "Start-Process -Verb RunAs -FilePath '%~f0'"
    exit /b
)

echo [1/4] Автозапуск при входе в Windows (Планировщик заданий)...
schtasks /Create /TN "GTA3MP Server" /TR "wscript.exe \"%~dp0run_hidden.vbs\"" /SC ONLOGON /RL HIGHEST /F >nul
if errorlevel 1 (echo   [!] Не получилось) else (echo   готово)

echo [2/4] Брандмауэр: UDP 7777...
netsh advfirewall firewall show rule name="GTA3MP Server UDP 7777" >nul 2>&1 || netsh advfirewall firewall add rule name="GTA3MP Server UDP 7777" dir=in action=allow protocol=UDP localport=7777 >nul
echo   готово

echo [3/4] Питание (только от сети): не засыпать, не уходить в гибернацию,
echo       закрытие крышки - ничего не делать. От батареи всё как было.
powercfg /change standby-timeout-ac 0
powercfg /change hibernate-timeout-ac 0
powercfg /setacvalueindex SCHEME_CURRENT SUB_BUTTONS LIDACTION 0
powercfg /setactive SCHEME_CURRENT
echo   готово

echo [4/4] Запускаю сервер в фоне...
taskkill /IM gta3mp-server.exe /F >nul 2>&1
wscript.exe "%~dp0run_hidden.vbs"
echo.
echo Сервер работает в фоне. Журнал: %~dp0server.log
echo Остановить и убрать автозапуск: uninstall_autostart.bat
pause
