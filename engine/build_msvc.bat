@echo off
set CC=
set CXX=
call "G:/Program Files/Microsoft Visual Studio/18/Community/VC/Auxiliary/Build/vcvars64.bat" >nul 2>&1
cd /d G:/code/galgame02/engine
if exist build-app\CMakeCache.txt del /f /q build-app\CMakeCache.txt
if exist build-app\CMakeFiles rmdir /s /q build-app\CMakeFiles
cmake -S . -B build-app -G Ninja -DCMAKE_BUILD_TYPE=Debug -DGAL_BUILD_APP=ON -DCMAKE_C_COMPILER="G:/Program Files/Microsoft Visual Studio/18/Community/VC/Tools/MSVC/14.51.36231/bin/Hostx64/x64/cl.exe" -DCMAKE_CXX_COMPILER="G:/Program Files/Microsoft Visual Studio/18/Community/VC/Tools/MSVC/14.51.36231/bin/Hostx64/x64/cl.exe" -DCMAKE_LINKER="G:/Program Files/Microsoft Visual Studio/18/Community/VC/Tools/MSVC/14.51.36231/bin/Hostx64/x64/link.exe" -DCMAKE_AR="G:/Program Files/Microsoft Visual Studio/18/Community/VC/Tools/MSVC/14.51.36231/bin/Hostx64/x64/lib.exe" -DCMAKE_RANLIB="G:/Program Files/Microsoft Visual Studio/18/Community/VC/Tools/MSVC/14.51.36231/bin/Hostx64/x64/lib.exe" -DCMAKE_MT="C:/Program Files (x86)/Windows Kits/10/bin/10.0.22621.0/x64/mt.exe" -DCMAKE_RC_COMPILER="C:/Program Files (x86)/Windows Kits/10/bin/10.0.22621.0/x64/rc.exe"
if errorlevel 1 exit /b 1
cmake --build build-app --target %* -j 4
