@echo off
setlocal
cd /d "%~dp0"
echo AgroMind dashboard at http://127.0.0.1:3030/
echo Keep this window open while testing. Press Ctrl+C to stop the server.
node --env-file-if-exists=.env server.mjs
if errorlevel 1 pause
