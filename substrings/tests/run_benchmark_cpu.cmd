@echo off
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0run_benchmark_cpu.ps1" %*
