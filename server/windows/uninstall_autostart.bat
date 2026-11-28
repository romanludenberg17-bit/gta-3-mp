@echo off
chcp 65001 >nul
net session >nul 2>&1
if errorlevel 1 (
    powershell -NoProfile -Command "Start-Process -Verb RunAs -FilePath '%~f0'"
    exit /b
)
schtasks /Delete /TN "GTA3MP Server" /F >nul 2>&1
taskkill /IM cmd.exe /FI "WINDOWTITLE eq GTA3MP*" >nul 2>&1
wmic process where "CommandLine like '%%start_server.bat%%background%%'" delete >nul 2>&1
taskkill /IM gta3mp-server.exe /F >nul 2>&1
echo Автозапуск убран, сервер остановлен.
echo Настройки питания можно вернуть в Панели управления - Электропитание.
pause
