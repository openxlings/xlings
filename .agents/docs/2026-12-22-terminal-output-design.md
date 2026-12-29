# 终端输出：人视角的显示模型、布局与统一模块

- 日期：2026-12-22。状态：已评审，随 xlings 2026.12.22.2 实现。决策 D182 到 D202，验证 V121 到 V131。
- 范围：`xlings` 命令行写给人看的输出，即标准输出或标准错误是终端时的文字、颜色、图标、进度、空行与换行。
  不改变 `interface` 的 NDJSON、`--json`、`--agent` 与日志文件。
- 修订：位置、宽度、图标、实时区与文案由 `2026-12-23-command-line-look-design.md`（D203 到 D217）修订，随 2026.12.23.1 实现。
- 关系：颜色槽位沿用 `docs/specs/themes.md`；诊断的字段沿用 `docs/specs/diagnostics.md`；前端的选择沿用
  `xlings.terminal.uimode`。实现时新增规范 `docs/specs/terminal-output.md`，本文是它的依据。

## 1. 现状

依据：2026.12.22.2 开发构建在伪终端中以 40、60、80 列运行 21 条命令的结果，以及 `src`、`libxlings/src`、`modules` 的代码。

| # | 现象 | 实测或代码 | 原因 |
|---|---|---|---|
| 1 | 文字被切断且没有标记 | 40 列时 `detached` 显示为 `detache`；80 列时 `delete it for good` 显示为 `delete it for go` | ftxui 按画布裁剪，调用处自行估算宽度 |
| 2 | 句子在词中间折行 | `would not run h⏎ere`、`xlings.t⏎oml` | `log::` 不知道终端宽度 |
| 3 | 诊断的命令离标签很远，窄窗口中错位 | 标签列宽等于最长的标签，40 列时每一行都折断 | 标签与命令固定为两列 |
| 4 | 左边界有五种 | 0、2、4、9、10 列 | 每个调用处各写空格；格式串以空格或换行开头的 `println` 有 127 处 |
| 5 | 空行不一致 | `remove` 有连续两个空行，`list` 结尾没有空行，`info` 结尾有两个 | 每个面板自带首尾空行 |
| 6 | 颜色与含义不对应 | `declared`、`inactive` 用警告色；路径用成功色；列表每行都是加粗紫色 | 各处自行选色 |
| 7 | 图标没有信息 | 列表每一行都是 `◆` | 同上 |
| 8 | 重要信息被丢弃，次要信息被保留 | 60 列时 `subos list` 保留路径、丢弃命令数与包数 | 只会截断行尾 |
| 9 | 进度块的行数没有上限 | 每个包占一行；帧高于窗口时光标上移在窗口顶端停止，旧帧会留在屏幕上（由代码推出，V126 先复现） | 只约束了宽度，没有约束高度 |
| 10 | 下载期间有日志时出现两份进度块 | `progress.cpp` 在位置未知时追加一帧 | 日志与进度没有共同的写出者 |
| 11 | 写终端的途径有六种，约 1000 处 | `log::` 812 处、`diag::emit` 71 处、`std::cout` 86 处、`println(stdout())` 26 处、`fwrite`/`fputs` 9 处、ftxui 19 处 | 没有统一的出口 |

第 1、8 项使用户读到错误或不完整的信息，是缺陷；其余是一致性与可读性问题。

## 2. 原则

1. **结论在前，下一步在后。** 每条命令最少只需一行；细节缩进且颜色减弱。
2. **重要信息不省略。** 放不下时换行；只有列表的说明文字与进行中的进度可以缩短或去除，缩短处以 `…` 标明。
3. **颜色与图标各有唯一含义。** 去掉颜色后，含义仍由图标或文字表达。
4. **布局由可用宽度计算，不设断点。** 任何内容不超出窗口，由程序换行，不由终端折断。
5. **只有写出者决定位置、空行与换行。** 调用处只说明内容是什么。
6. **宽度只影响给人看的画面。** 管道、文件、CI 与 agent 得到完整文字，不换行、不省略、没有颜色与光标控制。

## 3. 统一模块

### 3.1 分层

```text
libxlings（库）      产生事件、日志行、诊断；不排版、不选色、不写终端
      │ log::Front：行、诊断          │ EventStream：数据事件
      ▼                              ▼
modules/ui          xlings.ui：人看到什么
  block   显示块：数据类型，draw(块, Room) → 字符串，纯函数
  view    每个界面一个文件：事件 → 块（list、info、plan、progress、subos、doctor、help、diagnostic）
  prompt  选择与确认（唯一继续使用 ftxui 的部分）
      │ 字符串
      ▼
modules/terminal    xlings.terminal：怎样写到终端
  prose   显示宽度、换行、省略（唯一实现）
  screen  唯一的写出者：块、实时区、状态行、空行、光标、窗口尺寸
  theme / palette / glyph / uimode（已有）
```

`Room` 是绘制一个块所需的全部环境：`{ width, height, color, ascii, plain }`。绘制函数不读环境变量，也不查询终端，因此可以在任意宽度下测试。

- **D182（归属）**：在现有的 `modules/ui` 与 `modules/terminal` 上收敛，不新增第三个包。`src/cli_render.cpp`、
  `info_panel.cpp`、`banner.cpp`、`table.cpp` 与 `progress.cpp` 的内容移入 `view`，原文件删除。不取的做法：新建
  `modules/cli-output`，它与 `modules/ui` 的职责相同，会形成两处实现。
- **D183（库不绘制）**：libxlings 提供 `log::set_front(Front)`；`xlings` 程序启动时安装 `xlings.ui` 的实现。没有安装时，
  日志行与诊断按现在的纯文字写出。作为库使用的程序（例如 mcpp）因此不受影响，`set_sink` 的行为不变。
- **D184（静态内容不用 ftxui）**：列表、面板、进度由 `block` 直接生成字符串，ftxui 只用于选择与确认。理由：静态内容只需要
  列宽计算，而 ftxui 的裁剪是现状第 1 项的来源，其输出还需要去除补齐空格与 NUL。
- **D185（检查）**：新增 `tools/lint_terminal_output.sh`。在两个模块之外禁止直接写 `stdout`/`stderr`、SGR 与光标序列、图标
  字面量，以及以空格或换行开头的输出格式串。`--json`、NDJSON 与剪贴板序列在例外表中列出并写明理由。

### 3.2 显示块

块的种类是封闭的，新界面由它们组合：

| 块 | 内容 | 用于 |
|---|---|---|
| `Result` | 标记、动作、对象、补充说明 | 一项操作的结果 |
| `Rows` | 若干列，每列声明溢出方式与优先级 | `list`、`search`、`subos list`、安装计划 |
| `Fields` | 标签与值 | `info`、`config`、`self doctor` |
| `Message` | 级别、摘要、来源、事实、下一步 | 全部诊断 |
| `Text` | 段落，可含行内角色 | 帮助、说明 |
| `Live` | 若干进行中的行与一行合计 | 下载、安装、更新 |

库中的状态行以 `log::done`、`log::step`、`log::detail` 代替自带缩进与图标的 `println`。

- **D186（行内角色）**：句子中的包坐标与反引号内的命令由 `prose` 识别并着色；行首标记与级别由调用处以类型给出，不从文字猜测。

## 4. 颜色与图标

### 4.1 颜色

- **D187**：每个角色一种含义，沿用现有的九个主题槽位。

| 角色 | 含义 | 使用处 |
|---|---|---|
| `text` 加粗 | 本行的主语 | 列表中的包名、摘要中的对象 |
| `accent` | 可以输入或当前选中的内容 | 命令、当前项图标、进行中的圆环、进度条 |
| `alt` | 句子中的包坐标 | `xim:ninja@1.12.1` |
| `success` | 已完成 | 只用于完成图标 |
| `warn` | 需要注意 | 只用于警告图标与 `degraded` 状态 |
| `error` | 失败 | 只用于失败图标 |
| `muted` | 次要信息 | 标签、说明、路径、版本来源、普通状态 |

- 成功、警告与失败只给标记着色，正文保持默认色。整行着色会使多条结果难以阅读。
- `declared`、`inactive` 是普通状态，用 `muted`。
- 列表中包名加粗、`xim:` 与 `@版本` 用 `muted`。

### 4.2 图标

- **D188（两套点阵图标）**：图标以盲文点阵字符（U+2800 到 U+28FF）自行绘制。每个图标占两个字符，即同一个 4×4 点格，因此大小与位置一致。
  线形 `line` 以细线构成，块形 `block` 以填满的点格构成；`ascii` 用于不能显示点阵的终端。

| 含义 | `line` | `block` | `ascii` |
|---|---|---|---|
| 等待 | `⢎⡱` 圆环 | `⣀⣀` 底线 | `..` |
| 进行中（逐帧） | `⢆⡱ ⢎⡰ ⢎⡡ ⢎⡑ ⢎⠱ ⠎⡱ ⢊⡱ ⢌⡱` 缺口转动 | `⣤⣀ ⣶⣤ ⣿⣶ ⣶⣿ ⣤⣶ ⣀⣤` 波形推进 | `->` |
| 完成 | `⢄⠎` 勾 | `⣿⣿` 填满 | `ok` |
| 失败，错误 | `⡱⢎` 叉 | `⡱⢎` | `xx` |
| 警告 | `⢘⡃` 叹号 | `⢘⡃` | `!!` |
| 当前项，下一步的命令 | `⡷ ` 三角 | `⡇ ` 竖线 | `> ` |
| 进度条 | `⠶⠶⠶⠦⠤⠤⠤` 粗线与细线 | `⣿⣿⣿⣧⣀⣀⣀` 满格与底线 | `###---` |

  - 一项操作在同一位置由等待变为进行中，再变为完成或失败，文字不移动。两套中这一过程各自连贯：圆环转动后变为勾；底线起伏后填满。进行中的任何一帧都
    不与等待或完成的图标相同，因此截取任意时刻的画面含义都明确。
  - 失败与警告在两套中相同：它们在任何主题下都应当立即可辨。
  - `line` 的进度条以 `⠦` 表示半格；`block` 以 `⡀⡄⡆⡇⣇⣧⣷` 表示八分之一格。
  - 原有的 `✓ ✗ ⚠ ▸ ↓ ○ ◆ • ›` 在终端上不再使用；`·`、`→`、`…` 是标点，不是图标。

  采用点阵的依据：盲文字符的 East Asian Width 为 N，在中文终端中恒为一列，而 `↓`、`○`、`█` 为 A，宽度取决于终端设置；`⚠` 在部分终端中
  以彩色表情绘制。

- **D202（图标与配色成对）**：图标是主题的一部分，与已有的 `selector` 键相同：主题文件的可选键 `icons` 取 `line`、`block` 或 `ascii`，未写时沿用
  内置主题的 `line`。选择主题因此同时得到相配的颜色与图标，不需要第二次设置。

| 主题 | 图标 | 配色 | 适用 |
|---|---|---|---|
| `default` | `line` | 青色强调，紫色坐标，冷灰次要信息 | 日常使用 |
| `indigo`（新增） | `block` | 靛蓝强调，天蓝坐标，暖灰次要信息 | 偏好柔和颜色与较重图标 |
| `mono` | `line` | 无色相，沿用现值 | 不依赖颜色辨认 |
| `high-contrast` | `block` | 沿用现值 | 强光与投影；填满的点格在远处更清楚 |

  `indigo` 的取值：

| 槽位 | 深色背景 | 浅色背景 |
|---|---|---|
| `accent` | `#A5B4FC` | `#4338CA` |
| `alt` | `#7DD3FC` | `#0369A1` |
| `success` | `#4ADE80` | `#15803D` |
| `warn` | `#FBBF24` | `#A16207` |
| `error` | `#FB7185` | `#BE123C` |
| `text` | `#E7E5E4` | `#1C1917` |
| `muted` | `#A8A29E` | `#57534E` |
| `border` | `#44403C` | `#D6D3D1` |
| `surface` | `#292524` | `#F5F5F4` |

  `default` 有三个颜色的对比度低于 4.5:1，一并修正：深色背景（`#1E1E1E`）下 `alt` 为 4.2、`error` 为 4.4，改为 `#C084FC`（6.3）与 `#F87171`
  （6.0）；浅色背景（`#FFFFFF`）下 `accent` 为 3.7，改为 `#0E7490`（5.4）。其余颜色不变。

- **D201（选择与退回）**：`xlings config --icons auto|line|block|ascii` 可以单独指定图标，默认 `auto`，即采用主题所写的一套。字符集不是 UTF-8 或
  `TERM=linux` 时，`auto` 为 `ascii`。程序无法查询字体是否含有某个字形，实测 DejaVu Sans Mono 不含盲文区，显示依赖终端的字体回退；显示为方框时由
  用户选择 `ascii`。Windows 传统控制台的默认值由 V130 的截图确定。各套字形只在 `glyph` 中定义。

- **D189（级别标记）**：终端上 `[error]`、`[warn]` 显示为失败与警告图标，普通消息不带 `[xlings]`；`[debug]` 保留。管道与日志文件中的
  标签不变，因此脚本中的 `grep '\[error\]'` 继续有效。

## 5. 布局

### 5.1 位置与空行

- **D190（缩进）**：图标在第 0 列，文字从第 3 列开始；没有图标的从属行同样从第 3 列开始。续行与所续内容对齐，因此左边界只有一条。
- **D191（空行）**：
  1. 命令的输出没有首尾空行；
  2. 同一块内部没有空行，连续的 `Result` 之间没有空行；
  3. 不同种类的块之间恰有一个空行；
  4. 诊断与其前后的内容之间有一个空行，诊断的从属行不隔开；
  5. 空行由 `screen` 在写下一块时补上，调用处不能写空行。
- **D192（标题）**：用户刚输入的命令已说明正在显示什么，因此 `list`、`search` 不再有标题，末行给出合计。`info` 以对象名作
  标题，`config` 与 `self doctor` 没有标题；不画分隔线，分组以空行表示。

### 5.2 宽度

- **D193（放不下时的处理）**：每一列声明一种方式。

| 方式 | 行为 | 适用 |
|---|---|---|
| `Keep` | 不缩短、不断开；放不下时独占一行 | 包坐标、版本、命令 |
| `Wrap` | 换行，续行对齐；路径在 `/` 之后换行 | 摘要、原因、字段的值、路径、数量 |
| `End` | 尾部省略：`a small build system wi…` | 仅 `list` 与 `search` 的说明文字，`info` 给出全文 |
| `Drop` | 整列去除 | 仅实时区的速度、剩余时间、总量，它们随后消失 |

  除 `End` 与 `Drop` 的两处之外，画面中没有任何内容被缩短或去除，窄窗口只增加行数。同一列在所有行中采用相同的方式，因此列始终对齐。
  `list` 在说明不足 12 列时把说明移除，其余列不变。

- **D200（agent 与程序）**：
  - 标准输出不是终端、`--agent` 或 `XLINGS_AGENT_MODE=1` 时没有宽度限制：说明文字也是全文，没有实时区、换行与图标点阵。
  - agent 在伪终端中运行而没有声明时，终端判定会把它当作人。`uimode` 增加一张数据表，列出各 agent 设置的环境变量；命中时绘制
    与管道中相同的文字。表中的变量名在实现时逐个依官方文档核实，不凭推测加入。它只决定绘制，不改变是否询问确认，后者仍只由显式声明决定。
  - 未被识别的情况由 D193 兜底：除列表说明与实时区外没有信息丢失。

- **D194（上限与下限）**：正文每行最多 100 列，窗口更宽时不再加长；表格使用实际需要的宽度，最多 120 列。下限为 24 列，更窄时按
  24 列计算。标签与值并排时，值列不足 24 列且放不下的值移到下一行并缩进，其余的值留在列中。
- **D195（中文）**：东亚宽字符占两列；中文在字与字之间可以换行，`，。；：）」` 等不出现在行首，`（「` 不出现在行尾。拉丁词与路径不在
  中间断开。

### 5.3 实时区

- **D196（形态）**：实时区是屏幕底部一块可以重写的行，由 `screen` 独占。
  - **高度**：最多 `min(窗口高度 − 4, 8)` 行，且恒有一行合计。圆环每 100 毫秒前进一帧，表示程序仍在运行。只列出正在进行的项；已完成与等待的项计入合计。
  - **刷新**：每秒最多 10 次。操作在 300 毫秒内完成时不出现实时区。
  - **日志**：先擦除实时区，写日志，再重画，因此日志在上方累积，进度只有一份。
  - **窗口变化**：每帧读取尺寸；窗口窄于上一帧的某一行时，终端对该行的处理各不相同，此时另起一帧，不覆盖已有内容。
  - **结束**：擦除实时区，留下 `Result` 行。成功的包不超过 8 个时各占一行，更多时只留一行合计；失败的包总是逐个列出。
  - **光标**：始终可见，因此中断后没有需要恢复的状态。
- **D197（内容）**：每行为转动的圆环、包名、进度、速度；合计行为进度条、百分比、已下载与总量、剩余时间。百分比不带小数。取消包名逐字变色与
  闪烁，它们与进度条表达同一信息。宽度不足时依次去除剩余时间、速度、总量，进度条最短 10 列，再不足时去除。
- **等待**：没有字节数的步骤（检查索引、连接镜像）使用一行状态行，超过 3 秒后显示已用秒数，由下一次输出替换。

## 6. 各命令的样式

以下为去除颜色后的文字，图标为 `line`。80 列：

```text
$ xlings update
⢎⡡ index awesome  412 KB                             （状态行，完成后被替换）
⢄⠎ index up to date
   xim 887cf8d2 · awesome 2026.12.22.1 · scode 2026.12.22.1 · d2x 2026.12.22.1

$ xlings install jq ninja node -y                     （进行中）
⢎⡡ xim:node@24.21.0    45%   8.2 MB/s
⢎⡡ xim:ninja@1.12.1    80%   1.1 MB/s
⡷  ⠶⠶⠶⠶⠶⠶⠶⠶⠶⠶⠶⠦⠤⠤⠤⠤⠤⠤⠤⠤⠤⠤⠤⠤⠤⠤⠤⠤  42%  21.4 / 50.9 MB  1/3  4 s left

$ xlings install jq ninja node -y                     （完成后）
⢄⠎ xim:jq@1.8.2        1.0 MB
⢄⠎ xim:ninja@1.12.1    0.3 MB
⢄⠎ xim:node@24.21.0   49.6 MB

   3 packages installed in 6 s · declared in subos/default/xlings.toml

$ xlings install jq -y
⢄⠎ xim:jq@1.8.2 is already installed
⡷  xlings install xim:jq@1.8.2 --reconfig   run its configuration again

$ xlings remove jq -y
⢄⠎ xim:jq@1.8.2 removed from SubOS default
   its files are kept: SubOS box9 uses them

$ xlings list
   xim:cmake@4.5.1                A Powerful Software Build System
   xim:fontconfig@2.15.0.1        Library for configuring and customizing font…
   xim:glibc@2.44.3     inactive  The GNU C Library
   xim:ninja@1.12.1     declared  a small build system with a focus on speed

   15 packages · 4 inactive · SubOS default

$ xlings use ninja 1.10.0
⡱⢎ ninja is 1.12.1 in this project's declaration, so 1.10.0 would not run here
   from  ./xlings.toml → [dependencies] ninja
   nothing was changed
⡷  xlings install ninja@1.10.0   change the declaration and install it
⡷  xlings use ninja 1.10.0 -g    use it in the shell's SubOS instead

$ xlings subos list
⡷  default   3 packages  16 commands  ~/.xlings/subos/default
   develop   3 packages  14 commands  ~/.xlings/subos/develop
```

同样的内容在 40 列，只有列表说明与进度的次要数字被去除：

```text
⡱⢎ ninja is 1.12.1 in this project's
   declaration, so 1.10.0 would not run
   here
   from  ./xlings.toml → [dependencies]
         ninja
   nothing was changed
⡷  xlings install ninja@1.10.0
   change the declaration and install it
⡷  xlings use ninja 1.10.0 -g
   use it in the shell's SubOS instead

   xim:fontconfig@2.15.0.1
   xim:glibc@2.44.3     inactive

⡷  default   3 packages  16 commands
   ~/.xlings/subos/default
   develop   3 packages  14 commands
   ~/.xlings/subos/develop

⢎⡡ xim:node@24.21.0    45%
⡷  ⠶⠶⠶⠶⠶⠶⠶⠶⠦⠤⠤⠤⠤⠤⠤⠤⠤⠤⠤⠤  42%  1/3
```

`block` 只替换图标与进度条，文字与位置相同：

```text
⣿⣿ xim:jq@1.8.2        1.0 MB
⣿⣶ xim:node@24.21.0    45%   8.2 MB/s
⣀⣀ xim:ninja@1.12.1
⡇  ⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⣧⣀⣀⣀⣀⣀⣀⣀⣀⣀⣀⣀⣀⣀⣀⣀⣀  42%  21.4 / 50.9 MB  1/3
```

- **D198（文案）**：摘要是一个小写开头的完整陈述，不带句号；下一步给出可以直接运行的命令，说明在命令之后且以动词开头；路径在主目录下时写作
  `~`；不使用「please」、感叹号与括号中的长句。全部界面文字进入 `en` 与 `zh` 两份目录，测试检查两者的键一致。
  诊断 `scope.shell_elsewhere` 按此写为：结果行 `xim:ninja@1.12.1 installed into this project's SubOS`，
  从属行 `this shell is in SubOS develop`，下一步 `xlings subos use`。

## 7. 兼容

- **D199（非终端输出）**：
  - 日志行与诊断逐字节不变；
  - `list`、`search`、`info`、`subos list` 的数据行内容与顺序不变，按去除行首空格与空行后比较；标题、合计与分隔线可以变化，在发布说明中列出；
  - `--json` 与 NDJSON 逐字节不变；`--agent`、`--ui-mode cli` 与识别出的 agent 得到的内容和管道相同；
  - `NO_COLOR` 只去除颜色，布局与图标不变；`XLINGS_TERM_WIDTH` 的含义不变。
- 已有的主题文件继续有效，未写 `icons` 时为 `line`；`xlings config --theme` 与诊断代码不变；新增配置键 `icons` 与内置主题 `indigo`。
  较早的版本读取含 `icons` 的主题文件时忽略该键，其余内容照常生效。
- Windows：控制台的长输出按写入上限分段（openkal-windows 0.24.5 已修正丢失的问题），绘制层不需要平台分支。

不在范围内：边框与表格线、圆环以外的动画、分页器、终端超链接、主题对布局的控制、`line` 与 `block` 之外的图标集。它们增加机制，而不增加信息。

## 8. 验证

| 编号 | 内容 | 判据 |
|---|---|---|
| V121 | 每个 `view` 在 24、40、60、80、120 列，`en` 与 `zh` 下的文字 | 各宽度下文字相同；每一行的显示宽度不超过窗口，单独的长标识除外 |
| V122 | 省略 | 包坐标、版本与命令在所有宽度下完整；缩短只出现在 `list`、`search` 的说明中并有 `…`；24 列画面去除换行后，其余文字与管道中的内容一致 |
| V123 | 空行 | 任意块序列中没有首尾空行与连续空行 |
| V124 | 颜色 | 含颜色的输出去除 SGR 后与 `NO_COLOR` 的输出相同；内置主题在深、浅背景下对比度不低于 4.5:1 |
| V125 | 非终端 | 与 2026.12.22.1 的输出按 D199 比较 |
| V126 | 进度 | 伪终端 80×24 与 40×12，90 个包，进行中写日志并改变窗口尺寸；由终端仿真得到的屏幕中进度区只有一份，日志完整 |
| V127 | 中断 | Ctrl-C 之后实时区已去除，光标可见，终端设置不变 |
| V128 | 图标 | `TERM=linux` 与 `icons = ascii` 下没有盲文字符；三套图标的宽度均为两列；每个内置主题得到 D202 所列的一套，`--icons` 优先于主题 |
| V131 | agent | 40 列伪终端中带 `--agent`、`XLINGS_AGENT_MODE=1` 或识别表中的变量时，输出与管道中的相同 |
| V129 | 检查脚本 | 两个模块之外没有直接写终端的调用；对每类违例各有一个反例 |
| V130 | 平台 | Linux、macOS 与 Windows 的 CI 运行 V121 到 V128；Windows Terminal 与传统控制台的截图各一份 |

## 9. 实施与依赖

一个 PR，随 xlings 2026.12.22.2 发布。

| 步骤 | 内容 | 依赖 |
|---|---|---|
| T1 | `prose` 的宽度、换行（含中文）与省略，替换 `layout.cppm` 中的同类函数 | — |
| T2 | `screen`：写出、空行、状态行、实时区、光标 | T1 |
| T3 | `block` 的六种块与 `Room` | T1 |
| T4 | `log::Front`、`log::done/step/detail`；程序安装前端 | T2、T3 |
| T5 | `view`：诊断、结果、列表、字段、计划、进度、帮助；删除旧渲染文件 | T3、T4 |
| T6 | 其余直接写终端的调用改用 T4、T5；`tools/lint_terminal_output.sh` | T4、T5 |
| T7 | 文案与 `en`、`zh` 目录；`docs/specs/terminal-output.md`、`themes.md`（`icons` 键、`indigo`、三个修正的颜色）、诊断代码表 | T5 |
| T8 | V121 到 V131 | T5、T6 |

## 10. 多角度检查

| 角度 | 结论 |
|---|---|
| 架构 | 库产生内容，`ui` 决定形态，`terminal` 写出；每一层只有一个实现 |
| 简洁 | 写终端的途径由六种减为一种，图标由 17 个减为 6 种含义，同一点格绘制，静态内容不再经过 ftxui |
| 稳定性 | 实时区的高度有上限，日志与进度由同一写出者排序 |
| 用户体验 | 每条命令先给结论；下一步可以直接复制；窄窗口以换行容纳重要信息 |
| 兼容与升级 | 脚本读取的标签与数据行不变（D199）；已有主题与配置继续有效；嵌入 libxlings 的程序不受影响（D183） |
| 跨平台 | 绘制是纯函数；平台差异只在 `luban.platform` 的终端查询中 |
| 一致性 | 颜色、图标、缩进与空行各有一张表，由检查脚本约束；图标随主题选择，机制与 `selector` 相同 |
| 测试 | 绘制不需要终端即可覆盖全部宽度；伪终端测试只用于实时区与光标 |
| 代价 | 约 1000 处调用需要归类，其中 `log::warn`、`log::error` 与诊断的调用处不变；标题与合计的文字会变化一次 |

## 11. 实施结果

| 验证 | 方式 | 结果 |
|---|---|---|
| V121、V122、V123、V124、V128 | `tests/unit/test_prose.cpp`、`test_ui_blocks.cpp`、`test_theme.cpp`；`tests/e2e/tui_output_contract_test.sh` 以 24 至 200 列运行 7 条命令 | 通过 |
| V125 | 17 条命令在管道与 `--agent` 下与 2026.12.22.1 逐行比较 | 数据行、日志行与诊断相同；标题、分隔线、合计与帮助的缩进变化 |
| V126 | `tests/e2e/download_progress_frames_test.sh` P4：20 个包，窗口由 120×24 变为 90×12 再变为 110×9，屏幕由终端仿真 `tests/e2e/terminal.py` 得到 | 进度区始终只有一份，至多 8 行，没有超出窗口的行 |
| V127 | 同一脚本 P5：下载中输入 Ctrl-C | 通过；修正前进度区留在屏幕上 |
| V129 | `tools/lint_terminal_output.sh` 的四条规则，各有一个反例 | 通过 |
| V131 | 40 列伪终端中，声明的与识别出的 agent 得到的内容与管道相同 | 通过 |

验证中发现并修正的缺陷：

| 发现 | 处理 |
|---|---|
| Ctrl-C 之后下载继续进行，两秒后程序被强制结束，进度区留在屏幕上：下载只接受调用者的取消，不查询本程序的结束请求 | 传输同时查询 `luban::runtime::stop_requested`；请求到达时 `screen::close` 立即移去进度区，此后不再出现；命令以一行「cancelled」结束 |
| 取消一批下载时，仍在排队的线程对同一把锁加锁两次；包数超过并发数时，经接口取消不再返回 | 删去第二次加锁；单元测试覆盖。该缺陷早于本设计 |
| 有一个包的大小未知时，总进度停在 0%，直到第一个包完成 | 大小齐全之前按每个包完成的比例计算 |
| 不能断开的值（网址）比标签右侧的空间宽时超出窗口 | 这样的值置于标签之下 |
| `list` 的合计在项目中写作 `SubOS _`，这是内部的名字 | 写作 `this project's SubOS` |
| 发布形态中 Ctrl-C 之后，运行器在终端上写出每个任务所在的调用，进度区因此不能去除。静态构建不经运行器，本地没有发现，由 CI 中发布包的 P5 发现 | openkal-run 0.8.6：接管了结束请求的程序一秒后仍在运行才写出，终端上不写（openkal-image#10）；以 ok 镜像对照，0.8.5 失败，0.8.6 通过 |

`--agent` 与 `XLINGS_AGENT_MODE=1` 保留原有的编号形式；识别出的 agent 得到管道的内容。V130 的截图没有取得，Windows 上的输出由 CI 的测试覆盖。

## 12. 显示模块成为一个库

2026.12.29.2 起，本设计的模块是独立的库 [mcpplibs/cliui](https://github.com/mcpplibs/cliui)，xlings 与 mcpp 引用同一修订。库中没有包管理器的内容：图标的含义、
文字与名字由程序给出。

| 原处 | 现处 |
|---|---|
| `modules/dots` | `mcpplibs.cliui.dots` |
| `modules/terminal` 的 glyph、palette、theme、prose、console、screen、uimode | `mcpplibs.cliui` 的 glyph、theme、prose、mode、screen；`modules/terminal` 只留下前端的选择（`Frontend`、`parse_mode`、`resolve`） |
| `modules/ui` 的 block、prompt、progress、help | `mcpplibs.cliui` 的 block、choice、progress、help；`modules/ui` 只留下 xlings 自己的画面与文字 |
| `compat.ftxui` | 不再使用：选择列表由 `choice` 绘制，它只重绘改变的行，与进度区使用同一个写入者 |

- **D284（一个写入者）**：选择列表此前由 ftxui 绘制，它有自己的事件循环与光标处理，与 §5.3 的实时区各写各的。两者合为 `screen` 之后，窗口改变大小、
  日志在选择期间写出，处理方式相同。
- **D285（主题的 `selector` 键）**：选择列表使用主题的强调色，`selector` 键不再起作用；写有它的主题文件仍然有效，读取时忽略。随附的两个主题删去该键。
- **D286（测试的归属）**：块、图标、点阵、分词的单元测试在 cliui 中；这里保留 xlings 画面的测试（`Screens.*`、`Frontend.*`）与四种宽度下的录制画面。

随后以终端模拟器还原 62 条命令在 40、60、80、100、140 列下的画面，逐屏检查越界、连续空行、残留的行与列的对齐，由此修正：

- **D287（宽的名字不移动整张表）**：命令、选项这类说明之前的名字是一列 `Reach`：列宽取所占行数最少的一个，更宽的名字的说明写在它的下一行、同一列中。
  此前一个 44 列的选项使 60 列窗口中每一条命令的说明都移到下一行。
- **D288（旁注、路径、短列表）**：结果的旁注在同一行放不下时整体写在下一行；标签旁放不下的路径整条写在标签之下；一行放得下的列表是一行，其间两个空格；
  移到下一行的列不写列名。
- **D289（只有下级命令的命令）**：单独输入 `xlings subos`、`xlings self` 时列出下级命令及其说明，退出码仍为 2。
- **D290（时间）**：表中的时间对人写出距今多久，对程序写出时刻；`index list` 以 ⠶ 标出磁盘上的一份，`self log` 是同样的一张表。
- **D291（拒绝就是什么都不做）**：`xlings remove` 的提问被回答为否之后，包仍在，声明却被删去，并写出 `removed from subos default`。被拒绝的命令不再改写声明与锁。
- **D292（窄窗口中一项仍是一行）**：表格放不下时先略去不标识该项的列（SubOS 的目录、命令数，快照所需的版本、发布时间，`self log` 的时间、状态，会话的
  后端、进程号、时间），而不是把每一项拆成两行；事件的 `spare` 依次写出这些列。纯文本与供程序读取的记录始终有全部的列。问句在词之间折行。常用命令的
  事件在 40、60、80、100、120 列下由单元测试 `ViewLayout.*` 逐行核对。

验证（库的移动）：移动前后以 60、100 列与管道运行 19 条只读命令，除帮助页末尾的命令改为与正文同一种写法外，画面逐字节相同；录制画面（`Screens.*`）覆盖四种宽度下的安装与查询；真实伪终端中以方向键、回车与 Esc 操作选择列表；
单元测试 1825 例、端到端 443 例。
