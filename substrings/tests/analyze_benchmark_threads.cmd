@echo off
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0analyze_benchmark_threads.ps1" %*
