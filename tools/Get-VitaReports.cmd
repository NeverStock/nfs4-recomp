@echo off
setlocal EnableDelayedExpansion
pushd "%~dp0.." || exit /b 1
if not defined NFS4_VITA_HOST if exist "build\vita\report-host.txt" set /p "NFS4_VITA_HOST="<"build\vita\report-host.txt"
if not defined NFS4_VITA_HOST set /p "NFS4_VITA_HOST=Vita IP address: "
if not defined NFS4_VITA_HOST (
    popd
    exit /b 1
)
"build\.tools\python\python.exe" -u "vita\media\fetch_reports.py" --host "!NFS4_VITA_HOST!"
if errorlevel 1 (
    echo Could not finish. Check the paired Vita, its IP address and Wi-Fi.
    pause
    popd
    exit /b 1
)
start "" "build\vita\reports\index.html"
popd
