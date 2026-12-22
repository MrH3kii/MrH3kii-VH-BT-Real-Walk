@echo off
rem Release package: dist\VH-BT-Real-Walk-<version>[-<name>]\ (run build.cmd first)
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\package.ps1" %*
