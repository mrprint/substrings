@echo off
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0run_benchmark_threads.ps1" %*
