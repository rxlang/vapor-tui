# 鼠标协议原样穿透：根因、修复与回归

**现象**（Termux 截图）：地图第 7 行出现可见文本
`^[[<65;47;39M^[[<65;47;39M^[[<65;47;39M^[[<65;47;40M`，
其后大块斜线填充错位。这是 SGR 1006 滚轮事件的**原始字节被当作文本画进了帧**。

**一句话根因**：应用发出 `\033[?1000h\033[?1002h\033[?1006h` 开启鼠标追踪后，
stdin 仍处 `ICANON|ECHO` 状态，终端内核把到达的输入序列**回显**到 stdout。
`TTY::read_key` 原本「读前临时关 ECHO、读完立即 `tcsetattr` 恢复」的窗口式切换，
在两次读之间露出窗口；宿主注入 `vapor_io_t.read_key` 回调时更是完全不碰 termios。
于是协议字节既被应用读到，又被终端显示出来——「原样穿透」。

## 1. 实证（真实 pty）

用 `os.forkpty` / `pty.openpty` 起一对主从，从端发 `mouse_enable("sgr")` 后不读键，
主端注入 `\033[<65;47;39M\033[<65;47;39M`，从主端读回：

```
enable_bytes = b'\x1b[?1000h\x1b[?1002h\x1b[?1006h'
echo         = b'^[[<65;47;39M^[[<65;47;39M'
```

与截图逐字一致，说明**不是渲染层把字节拼进了帧，是 termios 回显**。
对应回归脚本 `tests/test_mouse_echo.py`（ctypes + forkpty）与
`make test_mouse_echo`；基线场景必须复现穿透，修复场景必须零穿透。

## 2. 三层修复

### 2.1 持久 non-ECHO（`TTY::enable_raw` / `disable_raw`）

`include/vapor/tty.hpp` 给全局 `TTY` 增加 `_raw_persistent` 与保存的 `termios`：

- `enable_raw()`：`tcgetattr(STDIN_FILENO)` 成功后关 `ICANON|ECHO`、
  置 `VMIN=VTIME=0`，**保留 `ISIG`/`IXON`（Ctrl-C 仍可用）**，幂等；
  非 tty 时无副作用返回 false。
- `disable_raw()`：恢复安装前的 termios；析构函数兜底调用。
- `TTY::read_key` 的 POSIX 分支：持久 raw 已开时**不再逐次 tcsetattr/恢复**，
  只 `select` + `read`；未开时保留原临时切换（向后兼容）。

### 2.2 C ABI 入口与 `io_install` 自动兜底

`vapor_tty_raw(int32_t enable)`（纯追加导出，**不占 `vapor_abi_t` 字段**）：

```c
vapor_tty_raw(1);    /* 进入持久 non-ECHO，保存原 termios */
vapor_tty_raw(0);    /* 恢复 */
vapor_tty_raw(-1);   /* 只查询，返回当前状态 1/0 */
```

`vapor_io_install` 在 `is_tty` 报告为真且 stdin 是真 tty 时**自动**调用 `enable_raw()`，
`vapor_io_clear` 自动 `disable_raw()`。这样注入 `read_key` 回调的宿主
（ctypes / 纯 C / Termux 应用）只要装了 IO 表就被兜住，无需理解 termios。

冻结面核对：`struct_size=2152`、`abi_version=1`、revision=14、`caps=0xffffffff` 全部不变；
仅导出符号 268 → **269**。

### 2.3 `MOUSE_*` 归一后的派发接线

`TTY::read_key` 早已把 SGR/X10 序列归一为 `MOUSE_<BUTTON>:<row>:<col>`，
但**归一后没有任何消费者**：宿主只能拿到字符串，容易自己把它（或原始字节）
当文本处理。补上：

- `mouse_event_from_key()` 把归一键名还原成 `MouseEvent`
  （`WHEEL_*` → `wheel=true, press=false`；`RELEASE` → `release=true`）。
- `App::dispatch_key` 识别 `MOUSE_` 前缀后调 `dispatch_mouse(e)`，
  因此 `vapor_app_dispatch_key` 的宿主路径也能到达 `mouse_handlers` / `HitRegion`，
  并照常执行 `key_handlers`（兼容原行为）。

`take_input_event` 的事件边界切分（粘连多序列、缺 ESC 的半截残留、非法参数丢弃、
不完整序列等待更多字节）保持 R14 之后那轮修复的语义，本轮不改。

## 3. 宿主用法

```c
/* 纯 C / ctypes：推荐顺序 */
vapor_io_install(&io);          /* is_tty=1 时自动开持久 raw */
tty_out(vapor_mouse_enable(...)); /* 或宿主自行发 ?1000h/?1002h/?1006h */
...
vapor_io_clear();               /* 自动恢复 termios */
```

宿主若完全自己接管 stdin（不装 `vapor_io_t`），在发追踪序列前显式调 `vapor_tty_raw(1)`、
退出前 `vapor_tty_raw(0)`。Termux 上 `vapor_termux_info()` 里的 `enable`/`disable`
字符串仍只是协议序列，**不含 termios 管理**，宿主需自行配对。

```cpp
/* C++ 内部 */
vapor::tty.enable_raw();
vapor::tty_out(vapor::mouse_enable("sgr"));
std::string k = vapor::read_key(0.05);   // 返回 MOUSE_WHEEL_DOWN:39:47
app->dispatch_key(k, {});                // 自动派发到 on_wheel / HitRegion
```

## 4. 验证

| 项 | 结果 |
|---|---|
| `make test` | **892 项全过**（`test_core` +12 断言、`test_mouse_echo` +8 断言） |
| `make test_ctypes` | 303 项全过 |
| pty A/B 基线（不调 raw） | `echo=b'^[[<65;47;39M^[[<65;47;39M'`，复现穿透 |
| pty A/B `vapor_tty_raw(1)` | `echo=b''`，零穿透 |
| pty A/B `vapor_io_install` 自动兜底 | `echo=b''`，零穿透 |
| 粘连 4 序列 | 连续 4 次 `read_key` 得 4 个 `MOUSE_WHEEL_DOWN:*`，第 5 次空，`io.write` 零输出 |
| 缺 ESC 半截 / 不完整序列 | 归一为 `MOUSE_*` 或不回吐，**绝不原样返回** |

## 5. 边界

- `enable_raw` 只在 `stdin` 是真 tty 时生效；管道 / CI / 测试夹具下无副作用，
  这也是 892 项断言能照旧跑的原因。
- 只关 `ICANON|ECHO`，不做完整 `cfmakeraw`：`ISIG` 保留，Ctrl-C、Ctrl-Z 行为不变，
  `IXON` 保留，输出后处理（`OPOST`）不动。
- 宿主若提供了 `read_key` 回调但**同时自己读同一个 stdin**，仍可能重复消费字节；
  归一切分在库侧按事件边界工作，宿主不应再并行读。
- tmux / 屏幕复用器下鼠标序列可能被包装（passthrough），`termios` 层面修复不变；
  协议字节的解析仍由 `parse_mouse_seq` 负责。
- `vapor_tty_raw` 是导出符号追加，`vapor_abi_t` 函数表与所有既有描述符尺寸**未改**，
  R1~R14 插件的 `struct_size` 判定照旧可用。
