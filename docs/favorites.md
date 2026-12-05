# RG34XXSP 官方前端收藏文件（`.favorite`）格式与校验说明

在 Anbernic RG34XXSP 官方系统前端（`dmenu.bin`）中，游戏列表内按 `START` 收藏/取消收藏的数据保存在：

- 收藏文件：`/mnt/data/misc/.favorite`
- 游玩历史：`/mnt/data/misc/.history`（同样使用下文所述的尾部 4 字节 CRC32 校验）

> [!CAUTION]
> **必须附带正确的 4 字节尾部 CRC32！**
> `dmenu.bin` 启动加载 `.favorite` 时会调用 `sub_1A720` 对整份文件做校验；如果校验结果不为 `0`，前端会直接执行 `remove("/mnt/data/misc/.favorite")` **删掉整个收藏文件**。

---

## 一、文件格式

文件由 **UTF-8 文本行** 与 **末尾 4 字节二进制 CRC32** 拼接而成：

```text
Version=1
L 雷神传说-光之继承者[简].md:MD:nul:2:1:0
A 阿斯特堡的恶魔.gba:GBA:nul:2:2:0
胧村正中文版.sh:PORTS:nul:3:3:0
<4-byte little-endian raw CRC32>
```

### 字段说明

1. **首行固定头**：`Version=1\n`
2. **每行一条收藏记录**：`<文件名>:<平台目录>:<核心或nul>:<来源掩码>:<序号>:<指定核心标志>\n`

| 字段 | 含义 | 示例 / 取值 |
| --- | --- | --- |
| `文件名` | 仅文件名（含扩展名，不含路径） | `E 恶魔城-晓月圆舞曲[简].gba`、`蔚蓝.sh` |
| `平台目录` | 对应 `Roms/` 下的系统目录名 | `GBA`、`SFC`、`MD`、`PS`、`PSP`、`NDS`、`FC`、`CPS1`、`PORTS` 等 |
| `核心或nul` | 默认核心填 `nul`；若强制指定核心则填 `.so` 核心名 | `nul` |
| `来源掩码` | `card_id \| (2 * is_retro_list)` 整数掩码 | 见下表 |
| `序号` | 从 `1` 开始递增的 1 基索引 | `1`, `2`, `3`, ... |
| `指定核心标志` | 未指定核心为 `0`，指定核心为 `1` | `0` |

### 来源掩码（bitmask）

逆向 `sub_1C620`、`sub_1C71C`、`sub_1CAD4`、`sub_1CCC4` 与 `sub_23D98` 可知，第 4 字段是一个位掩码：

- **`bit 0`（`& 1`）**：卡槽位置
  - `0` = TF1（`/mnt/mmc/Roms/...`）
  - `1` = TF2（`/mnt/sdcard/Roms/...`）
- **`bit 1`（`& 2`）**：所属入口列表
  - `0` = 原生“游戏室”列表（`unk_54740`）
  - `2` = “RA 游戏 / 移植”列表（`unk_55504`，包含 `GBA`、`SFC`、`MD`、`PS`、`PSP`、`NDS`、`FC`、`CPS1`、`PORTS` 等）

常见组合：
- **`2`**：TF1 上的 RA / 移植游戏（最常用）
- **`3`**：TF2 上的 RA / 移植游戏（例如放在 TF2 的 `PORTS/*.sh`）
- **`0` / `1`**：TF1 / TF2 上从“游戏室”入口收藏的游戏

---

## 二、尾部 CRC32 算法（`sub_1A6E8` / `sub_1A7A0` / `sub_1A720`）

与常见的 zlib `CRC32` 不同，`dmenu.bin` 使用的是**初值为 `0`、无末位取反**的原始 `0xEDB88320` CRC32：

- 多项式：`0xEDB88320`
- 初始值：`0x00000000`（**不是** `0xFFFFFFFF`）
- 结果处理：不进行 `^ 0xFFFFFFFF` 取反
- 存储方式：将文本部分（含最后一个 `\n`）算出的 32 位整数以**小端序 4 字节**（`<I`）直接追加到文件末尾。

追加后对**整份文件**再次运行同一 `raw_crc` 函数，结果必然为 `0`。

---

## 三、Python 批量生成 / 校验示例

```python
import struct

def make_table():
    table = []
    for i in range(256):
        v = i
        for _ in range(8):
            v = ((v >> 1) ^ 0xEDB88320) if (v & 1) else (v >> 1)
        table.append(v)
    return table

TABLE = make_table()

def raw_crc32(data: bytes) -> int:
    v = 0
    for b in data:
        v = (v >> 8) ^ TABLE[(v ^ b) & 0xFF]
    return v & 0xFFFFFFFF

def build_favorite_file(items: list[tuple[str, str, int]]) -> bytes:
    """
    items: [(filename, system_dir, flags), ...]
      - flags=2: TF1 RA/PORTS
      - flags=3: TF2 RA/PORTS
    """
    lines = ["Version=1"]
    for idx, (filename, system_dir, flags) in enumerate(items, 1):
        lines.append(f"{filename}:{system_dir}:nul:{flags}:{idx}:0")
    text = ("\n".join(lines) + "\n").encode("utf-8")
    crc = raw_crc32(text)
    payload = text + struct.pack("<I", crc)
    assert raw_crc32(payload) == 0
    return payload
```

---

## 四、写入后如何生效

1. **先备份原文件**：
   ```bash
   cp /mnt/data/misc/.favorite /mnt/data/misc/.favorite.bak
   ```
2. **注意不要先在掌机 UI 里操作收藏**：`dmenu.bin` 启动时只会读取一次 `.favorite` 到内存链表；若在重加载前在掌机上按 `START`，它会用内存里的旧链表覆盖磁盘文件。
3. **刷新前端**：
   - 直接重启掌机；或
   - 若已安装 `dmenu_fast`，执行 `touch /tmp/.dmenu_reload` 后进退任意游戏（或重拉 `dmenu.bin`）即可重新加载新版 `.favorite`。
