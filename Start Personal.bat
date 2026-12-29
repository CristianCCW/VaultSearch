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
title VaultSearch - Personal library
echo.
echo   VaultSearch   /   Personal library
echo.
echo Choose a trusted local folder. Subfolders are included (TXT, MD, HTML, DOCX, PDF).
echo Select a folder or paste its full path into the picker.
echo The index stores text and source information in personal-vault under this clone.
echo Choose the same folder and passphrase to reopen. There is no passphrase recovery.
"build-direct\vaultsearch.exe" personal --open
if errorlevel 1 pause
