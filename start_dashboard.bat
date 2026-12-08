@echo off
title Smart Clothesline 3D Dashboard
echo ========================================================
echo   KHOI CHAY SERVER SMART CLOTHESLINE 3D DASHBOARD
echo   Dang mo trinh duyet tai: http://localhost:5500
echo ========================================================
echo.
timeout /t 1 >nul
start http://localhost:5500
python -m http.server 5500 --directory "%~dp0dashboard"
if errorlevel 1 (
    echo.
    echo [Loi] May ban chua cai dat Python hoac chua them vao PATH.
    echo Dang mo truc tiep file dashboard\index.html...
    start "" "%~dp0dashboard\index.html"
)
pause
