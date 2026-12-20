@echo off
setlocal DisableDelayedExpansion
if "%~1"=="" (
    echo Drag a 48 kHz stereo or mono WAV file onto Separate.cmd.
    pause
    exit /b 1
)
set "out=%~dpn1-separated-%RANDOM%"
mkdir "%out%" || exit /b 1
"%~dp0gc-separate.exe" "%~dp0BandIt-v2.onnx" "%~f1" "%out%\Keep Voice Only.wav" "%out%\Keep Background Only.wav"
if errorlevel 1 (
    echo Could not separate audio. Check the input sample rate and available disk space.
    pause
    exit /b 1
)
start "" explorer.exe "%out%"
