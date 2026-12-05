# RG34XXSP dmenu_fast —— 官方系统前端秒进秒退加速器

基于 `LD_PRELOAD` 与内存热补丁的 Anbernic 官方系统前端（`dmenu.bin`）加速方案，解决官方/魔改系统**启动与退出游戏每次耗时 5 秒以上**的痛点，实现游戏退出后 **约 `0.25s`（250ms）秒回菜单且保留原光标位置**。

> [!WARNING]
> **适用范围声明（重要）**
> - **目前仅在 Anbernic RG34XXSP（2GB RAM，官方 Ubuntu 22.04 / Stock OS Mod）上实测试用过！**
> - 其他 H700 机型（如 RG35XXSP / RG35XX H / RG40XX 等）**未经实机测试**，且本方案的“方案 B 热挂起”依赖 `/mnt/vendor/bin/dmenu.bin` 特定版本的内存偏移（BuildID `879d25b2891857831af6496c291b7b79422e977c`）。
> - 为保证安全，程序内置**精确字节指纹校验**：若在其它机型或不同版本固件上指纹不匹配，会自动降级为仅启用 **方案 A**，不会对 `dmenu.bin` 进行危险的内存补丁。

---

## 一、为什么原厂系统进出游戏这么慢？

通过逆向分析 `/mnt/vendor/bin/dmenu.bin`（ARM32 ELF）与 `/mnt/vendor/ctrl/dmenu_ln` 调度脚本，查明了两个核心原因：

1. **暴力清空系统缓存**：`dmenu.bin` 每次启动和退出前都会执行 `system("sync")` 和 `system("echo 3 > /proc/sys/vm/drop_caches")`，强行清空 Linux 内核的全部 PageCache 与目录项/inode 缓存，把每次进出都变成“冷磁盘读取”。
2. **前端不常驻，每次销毁重建**：每次进游戏，`dmenu.bin` 都会释放上百张 UI 主题图片、5 个 TTF 字体并退出进程；游戏结束后再从零冷启动，重新加载主题图片、字体并全盘扫描双卡 `Roms/` 目录，耗时通常超过 5 秒。

---

## 二、加速方案原理

本工具编译为一个极小的 32 位 ARM `LD_PRELOAD` 共享库（`/mnt/vendor/lib/dmenu_fast.so`，**不修改磁盘上的 `/mnt/vendor/bin/dmenu.bin` 原文件**），分两层协同加速：

### 方案 A：拦截缓存清理与阻塞同步（所有版本通用）
- 拦截 `system("echo 3 > /proc/sys/vm/drop_caches")` ➔ 直接跳过，让主题、字体、核心与目录缓存常驻 2GB 内存。
- 拦截 `system("sync")` ➔ 直接跳过退出/写入 `/tmp/.next` 时的阻塞全盘刷盘。
- 拦截 `system("chmod 777 /tmp/.next")` ➔ 改为进程内直接调用 `chmod()` 系统调用，省去拉起 `/bin/sh` 开销。
- 构造初始化时立即 `unsetenv("LD_PRELOAD")`，绝不污染任何游戏或子进程。

### 方案 B：前端热挂起 + 原地硬件恢复（指纹匹配时自动启用）
在 `dmenu.bin` 主循环退出跳转点（`0x12e04`）注入内存跳板，当启动普通游戏/应用时：
1. **轻量挂起（~250~550ms）**：保留内存中已经加载好的所有主题图片 `SDL_Surface`、字体和双卡游戏列表；**仅释放独占硬件**（停掉手柄输入线程并关闭 `/dev/input/event*`、停掉音频线程并关闭声卡 `/dev/snd/pcmC0D0p`、调用 `SDL_QuitSubSystem(SDL_INIT_VIDEO)` 释放 `/dev/fb0` 与 `/dev/tty*`、释放全志 `ion`/`dmabuf`/`disp` 图层）。
2. **恢复显示规范**：依据 `/mnt/mod/ctrl/configs/fb.cfg` 将 `/dev/fb0` 还原为原厂 `720x480 32bpp ARGB8888`，避免因 16bpp 残留导致 RetroArch / Mali EGL 闪退或绿屏分屏；同时执行 `VT_UNLOCKSWITCH` 防止虚拟终端切屏死锁导致有背光黑屏。
3. **直接拉起游戏**：在干净子进程中执行 `/bin/sh /tmp/.next`（并重置 `SDL_NOMOUSE` 及关闭多余 fd）。
4. **原地秒回（~210~270ms）**：游戏退出后，恢复 16bpp `fbcon`、同步游戏内改动的音量与亮度、重拉全志显示层、音频与输入线程（重置 `dword_54674 = 1` 与 `dword_54D8C = 1`），**直接返回 `dmenu.bin` 主循环及离开前的菜单光标位置**。

### 智能回退机制
以下情况会自动跳过热挂起，走原版 `app_deinit` 安全退出流程：
- 关机、重启、`setRA.sh run`、测试模式等（`dword_22E7AC != 0`）；
- 启动脚本中包含 `dmenu.bin`、`loadapp`（例如会主动 `kill -9 dmenu.bin` 的独立移植包）或下载器/系统工具（`RixelHK`、`OldBits`、`tiny_scraper`、`mod_tools`、`mod_set` 等）；
- 检测到 `/tmp/.dmenu_reload` 标志文件（供手动强制刷新列表使用）。

---

## 三、实测效果（RG34XXSP）

实测 `/tmp/dmenu_fast.log` 数据：
- **挂起进入游戏耗时**：`270ms ~ 562ms`
- **退出游戏秒回菜单耗时**：`211ms ~ 266ms`（原版通常 `5000ms+`）

---

## 四、他人如何使用

> [!IMPORTANT]
> 请先确认你的设备已开启 SSH（或通过读卡器/ADB 写入系统分区），且先备份好重要数据。

### 方法 1：一键安装（推荐，通过 SSH）

1. 将本仓库中的 `prebuilt/dmenu_fast.so`、`scripts/install.sh`、`scripts/uninstall.sh` 上传到掌机同一目录（例如 `/tmp/dmenu_fast/`）：
   ```bash
   scp -r prebuilt scripts root@<掌机IP>:/tmp/dmenu_fast/
   ```
2. 登录掌机运行安装脚本：
   ```bash
   ssh root@<掌机IP>
   bash /tmp/dmenu_fast/scripts/install.sh
   ```
   脚本会自动：
   - 检查 `dmenu.bin` 指纹是否匹配（不匹配会提示并询问或仅启用方案 A）；
   - 备份原版 `/mnt/vendor/ctrl/dmenu_ln` 为 `/mnt/vendor/ctrl/dmenu_ln.orig`；
   - 安装 `/mnt/vendor/lib/dmenu_fast.so`；
   - 更新 `/mnt/vendor/ctrl/dmenu_ln` 并安全重启 `dmenu.bin`。

3. 安装后可查看运行日志确认是否生效：
   ```bash
   cat /tmp/dmenu_fast.log
   # 看到 "dmenu_fast: hot-patch installed at 0x12e04" 即表示方案 A+B 全部生效
   ```

### 方法 2：手动安装

1. 把 `prebuilt/dmenu_fast.so` 拷贝到掌机 `/mnt/vendor/lib/dmenu_fast.so`，权限设为 `755`。
2. 备份 `/mnt/vendor/ctrl/dmenu_ln` 为 `/mnt/vendor/ctrl/dmenu_ln.orig`。
3. 编辑 `/mnt/vendor/ctrl/dmenu_ln`，将 `app_scheduling` 与 `debug_app_scheduling` 中的：
   ```bash
   if $CMD > ...
   ```
   改为：
   ```bash
   if LD_PRELOAD=/mnt/vendor/lib/dmenu_fast.so $CMD > ...
   ```
4. 重启掌机即可生效。

### 如何卸载还原

运行仓库自带的卸载脚本（或手动将 `/mnt/vendor/ctrl/dmenu_ln.orig` 覆盖回 `dmenu_ln` 并重启）：
```bash
bash /tmp/dmenu_fast/scripts/uninstall.sh
```

---

## 五、已知注意事项

1. **新拷入游戏后的列表刷新**：由于方案 B 让 `dmenu.bin` 常驻内存，通过 Samba/SSH 新拷入 ROM 后列表不会自动重扫。只需：
   - 在掌机上进入一次任意系统工具/下载器再退出，或重启掌机；
   - 或通过 SSH 执行 `touch /tmp/.dmenu_reload`，下一次进退任意游戏时会自动冷重启刷新一次列表。
2. **仅测试过 RG34XXSP**：如果你在其他型号（如 RG35XXSP/H/Plus/CubeXX）上想使用方案 B，必须自行用 IDA/Objdump 核对你的 `dmenu.bin` 是否是同款 BuildID，以及各全局变量和 `0x12e04` 地址是否一致（若不一致，程序会自动仅启用方案 A）。

---

## 六、自行编译

支持使用 Linux `arm-linux-gnueabihf-gcc` 或 Windows Android NDK Clang 交叉编译：

### Linux（交叉编译器）
```bash
make
```

### Windows（Android NDK Clang）
需先从掌机提取 `/lib/arm-linux-gnueabihf/libc.so.6` 与 `libdl.so.2` 放在本地目录，然后执行：
```powershell
clang.exe --target=armv7a-linux-gnueabihf -mfloat-abi=hard -mthumb -O2 -fPIC -shared `
  -nostdlib -nodefaultlibs -fuse-ld=lld "-Wl,-soname,dmenu_fast.so" `
  src/dmenu_fast.c libc.so.6 libdl.so.2 -o prebuilt/dmenu_fast.so
```

---

## 七、相关逆向文档

- [官方前端收藏文件（`.favorite`）格式与 CRC32 校验说明](docs/favorites.md) — 通过 SSH 批量管理/导入收藏列表的字段定义与 Python 生成脚本。
