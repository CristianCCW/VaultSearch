@echo off
setlocal
cd /d "%~dp0"
if not exist "build-direct\vaultsearch.exe" (
    echo Build the direct MinGW target first. See DESKTOP.md.
    pause
    exit /b 1
)
set "VAULTSEARCH_STATE_DIR=%CD%\build-direct\personal-state"
set "VAULTSEARCH_PASSPHRASE="
echo Choose one folder of fictional UTF-8 .txt files. Only files directly inside it are included.
echo The index stores text and source information in personal-vault under this clone.
echo Choose the same folder and passphrase to reopen. There is no passphrase recovery.
"build-direct\vaultsearch.exe" personal --open
if errorlevel 1 pause
