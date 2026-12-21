@echo off
rem Launch the THROALL'IN external editor (Python standard library only).
rem On failure, keep the reason in a log and show it instead of
rem exiting with no window.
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
echo Python was not found. Please install Python 3.
pause
goto :end
:check
if %errorlevel% neq 0 (
    echo Failed to start the editor. See editor_error.log for details.
    type "%LOG%"
    pause
)
:end
endlocal
