@echo off
chcp 65001 >nul
cd /d "%~dp0"
rem Тестовый запуск: сервер + бот TestBot, который бегает кругами вокруг первого игрока.
rem Удобно проверять мультиплеер с одного телефона.
title GTA3MP Server (test bot)
gta3mp-server.exe -p 7777 -n "GTA3MP Test" -bot -upnp
pause
