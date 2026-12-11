@echo off
REM 在 Visual Studio 开发者命令提示符里运行
REM 编译 LG UltraFine 自动亮度小工具 (含图标)
rc /nologo app.rc
if errorlevel 1 exit /b 1
cl /nologo /O2 /DUNICODE /D_UNICODE /EHsc "小工具源码-main.cpp" app.res /link /SUBSYSTEM:WINDOWS /OUT:"LG-UltraFine-自动亮度.exe" setupapi.lib hid.lib comctl32.lib shell32.lib advapi32.lib
if errorlevel 1 exit /b 1
echo 编译完成: LG-UltraFine-自动亮度.exe
