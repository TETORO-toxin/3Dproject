@echo off
rem THROALL`IN 外部エディタを起動する。Python標準ライブラリだけで動く。
setlocal
cd /d "%~dp0"
where pythonw >nul 2>nul
if %errorlevel%==0 (
    start "" pythonw "%~dp0tuner.py"
) else (
    where pyw >nul 2>nul
    if %errorlevel%==0 (
        start "" pyw -3 "%~dp0tuner.py"
    ) else (
        echo Pythonが見つかりません。Python 3をインストールしてください。
        pause
    )
)
endlocal
