@echo off
rem 编译并运行转场模块自测（MSVC，零第三方依赖）
rem 在 "x64 Native Tools Command Prompt for VS" 中，于 engine/poc 目录下运行：
rem   build_transition_test.bat
cd /d %~dp0
cl /nologo /std:c++17 /utf-8 /EHsc /O2 /I..\include transition_module_test.cpp
if errorlevel 1 ( echo BUILD FAILED & exit /b 1 )
transition_module_test.exe
