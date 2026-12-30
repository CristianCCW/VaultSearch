@echo off
cd /d "%~dp0"
if not exist "build-direct\VaultSearch Desktop.exe" (
    echo Build VaultSearch first. See docs\desktop-development.md.
    pause
    exit /b 1
)
rem Development copy: its libraries stay inside this clone.
set "VAULTSEARCH_STATE_DIR=%CD%\build-direct\personal-state"
set "VAULTSEARCH_PASSPHRASE="
start "" "build-direct\VaultSearch Desktop.exe"
