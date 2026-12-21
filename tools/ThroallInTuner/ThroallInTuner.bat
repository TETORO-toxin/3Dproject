@echo off
rem THROALL`IN 外部エディタを起動する。Python標準ライブラリだけで動く。
rem 起動に失敗したときは理由を表示して止まる。窓が出ないまま
rem 終わることがないよう、エラー出力をログへ残す。
setlocal
cd /d "%~dp0"
set "LOG=%~dp0editor_error.log"
where pythonw >nul 2>nul
if %errorlevel%==0 (
    pythonw "%~dp0tuner.py" 2>>"%LOG%"
    goto :check
)
where pyw >nul 2>nul
if %errorlevel%==0 (
    pyw -3 "%~dp0tuner.py" 2>>"%LOG%"
    goto :check
)
echo Pythonが見つかりません。Python 3をインストールしてください。
pause
goto :end
:check
if %errorlevel% neq 0 (
    echo エディタの起動に失敗しました。詳細は editor_error.log を確認してください。
    type "%LOG%"
    pause
)
:end
endlocal
