@echo off
call "G://Program Files//Microsoft Visual Studio//18//Community//VC//Auxiliary//Build//vcvars64.bat" >nul 2>&1
where cl
cl 2>&1 | findstr /C:"Microsoft"
