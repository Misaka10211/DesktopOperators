@echo off
rem build.cmd - 用工作区里的 ESP-IDF v5.5.6 编这个工程（命令行备用路径）。
rem
rem 平时在 VSCode 里用 ESP-IDF 插件 + EIM 装的 v6.1.1 构建即可。
rem 这个脚本是给「插件出问题 / 想用命令行」时兜底的。
rem
rem 注意：
rem   1) 构建目录用 build-5.5，避免和插件的 build\ 互相覆盖（两套 IDF 的 CMake
rem      缓存不能混用，混用会报 --interface_version 之类看不懂的错）。
rem   2) dependencies.lock / managed_components 是两套 IDF 共用的。如果之前用
rem      v6 构建过（锁的是 esp_tinyusb 3.x），改用它之前先删掉：
rem          rmdir /s /q managed_components
rem          del dependencies.lock
rem      否则 5.5.6 会拿着 3.x 的包编，报错。
rem
rem   build.cmd set-target esp32s3
rem   build.cmd build
rem   build.cmd -p COM3 flash monitor
setlocal
call "%~dp0..\env.cmd"
set "IDF_COMPONENT_MANAGER=1"
rem 组件管理器的缓存默认在 %LOCALAPPDATA%\Espressif（这里建不出来），改到工作区
set "IDF_COMPONENT_CACHE_PATH=%~dp0..\esp-idf-tools\component-cache"
idf.py --no-hints -B build-5.5 %*
exit /b %ERRORLEVEL%
