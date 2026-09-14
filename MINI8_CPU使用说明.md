# MINI8 八位 CPU 使用说明

## 1. 项目文件

MINI8 CPU 使用 LogicCircuit.net 设计，相关文件如下：

| 文件 | 用途 |
|---|---|
| `电路项目.CircuitProject` | LogicCircuit 电路工程，包含 CPU、学习测试面板和基础逻辑模块 |
| `scripts/generate_mini8.py` | MINI8 CPU 与学习面板生成器 |
| `scripts/test_mini8.py` | LogicCircuit 自动仿真测试脚本 |

本机默认使用以下程序打开工程：

```text
C:\Program Files\LogicCircuit\LogicCircuit.exe
```

## 2. 打开学习测试电路

1. 启动 LogicCircuit。
2. 打开仓库根目录下的 `电路项目.CircuitProject`。
3. 在电路列表中选择 `MINI8学习测试电路`，其符号名称为 `MINI8 TEST`。
4. 进入运行模式，使用面板上的 `RESET` 和 `CLK` 控制 CPU。
5. 如需查看内部数据通路，可双击面板中的 `MINI8` 模块进入 `MINI8 CPU` 电路。

也可以在 PowerShell 中直接启动：

```powershell
& "C:\Program Files\LogicCircuit\LogicCircuit.exe" "F:\Users\Administrator\Documents\GitHub\DavidyanOS\电路项目.CircuitProject"
```

## 3. CPU 外部引脚

### 3.1 输入引脚

| 引脚 | 位宽 | 有效方式 | 说明 |
|---|---:|---|---|
| `CLK` | 1 位 | 上升沿 | 推进 CPU 一个微步骤。执行 HLT 后，内部时钟被禁止。 |
| `RESET` | 1 位 | 高电平 | 清零 PC、MAR、IR、A、微步骤计数器和 HALT 状态。 |

`RESET` 是高电平有效复位信号。手动操作时应先打开 RESET，再产生一个时钟脉冲，最后关闭 RESET。

### 3.2 状态输出引脚

| 引脚 | 位宽 | 说明 |
|---|---:|---|
| `A` | 8 位 | 累加器当前值。算术结果、立即数和内存读取结果都保存在 A 中。 |
| `MEM_F` | 8 位 | RAM 地址 `0xF` 的内容，是教学程序的结果观察端口。 |
| `PC` | 8 位 | 程序计数器，表示下一条待取指令的地址。 |
| `MAR` | 8 位 | 存储器地址寄存器。当前 RAM 只使用 MAR 的低 4 位。 |
| `IR` | 8 位 | 指令寄存器，高 4 位为操作码，低 4 位为操作数。 |
| `BUS` | 8 位 | CPU 内部公共三态数据总线的当前值。 |
| `STEP` | 2 位 | 当前微步骤，取值为 `0`、`1`、`2`、`3`。 |
| `ZERO` | 1 位 | 当 `A=0` 时为 1，否则为 0。JZ 指令使用该标志。 |
| `HALT` | 1 位 | 执行 HLT 后为 1，表示 CPU 已停止。RESET 可将其清零。 |
| `CONTROL` | 16 位 | 控制 ROM 当前输出的微指令控制字。 |

## 4. 学习面板说明

### 4.1 控制按钮

| 控件 | 类型 | 操作方法 |
|---|---|---|
| `RESET` | 保持开关 | 打开时持续输出高电平，关闭时输出低电平。 |
| `CLK` | 瞬时按钮 | 每点击一次产生一个时钟脉冲，推进一个微步骤。 |

### 4.2 状态指示灯

面板下方五列 8 位 LED 从左到右分别显示：

```text
A    PC    IR    BUS    MEM_F
```

每列 LED 从上到下依次表示 `bit0` 到 `bit7`。最上方是最低位，最下方是最高位。

例如，数值 5 的二进制为 `00000101`，因此对应列的 `bit0` 和 `bit2` LED 点亮。

面板还包含以下状态灯：

| 指示灯 | 说明 |
|---|---|
| `STEP bit0` | 微步骤值的最低位 |
| `STEP bit1` | 微步骤值的最高位 |
| `ZERO` | 累加器 A 等于 0 时点亮 |
| `HALT` | CPU 执行 HLT 后点亮 |

`CONTROL`、`MAR` 等更详细的信号可进入 `MINI8 CPU` 内部或查看 CPU 输出引脚进行观察。

## 5. 推荐的手动实验流程

### 5.1 初始化 CPU

1. 打开 `RESET` 开关。
2. 点击一次 `CLK`。
3. 确认主要寄存器和 HALT 状态被清零。
4. 关闭 `RESET` 开关。
5. 此时 CPU 已准备从 RAM 地址 0 开始执行。

如果 RESET 一直保持打开，后续时钟不会正常执行程序。

### 5.2 单步执行

每点击一次 `CLK`，CPU 推进一个微步骤。观察重点如下：

| STEP | 阶段 | 主要动作 |
|---:|---|---|
| 0 | 取指地址 | PC 输出到 BUS，BUS 装入 MAR。 |
| 1 | 读取指令 | RAM 输出到 BUS，BUS 装入 IR，同时 PC 加 1。 |
| 2 | 执行准备 | 根据指令装入立即数、内存地址或跳转地址。 |
| 3 | 执行完成 | 完成内存读取、加法、减法或内存写入。 |

并非每条指令都会使用全部四个步骤。例如 HLT 在执行步骤设置停机状态，JMP 和成功的 JZ 在执行准备阶段装入 PC。

### 5.3 判断运行完成

当 `HALT` LED 点亮时，CPU 已停止。继续点击 CLK 不会推进内部 CPU 时钟。

内置程序执行完成后的正确状态为：

```text
A     = 5
MEM_F = 5
HALT  = 1
```

若要重新运行，应再次执行完整复位流程。

## 6. 指令格式

每条指令占 1 字节：

```text
bit 7                              bit 0
+------------------+------------------+
| opcode，高 4 位  | operand，低 4 位|
+------------------+------------------+
```

机器码计算方式：

```text
机器码 = (opcode << 4) | operand
```

例如：

| 汇编形式 | 计算 | 机器码 |
|---|---|---:|
| `LDI 3` | `(1 << 4) | 3` | `0x13` |
| `ADD E` | `(4 << 4) | 0xE` | `0x4E` |
| `STA F` | `(3 << 4) | 0xF` | `0x3F` |
| `HLT` | `(8 << 4) | 0` | `0x80` |

## 7. 指令集

| 操作码 | 指令 | 操作 | 说明 |
|---:|---|---|---|
| `0x0` | `NOP` | 无 | 不执行数据操作。 |
| `0x1` | `LDI n` | `A = n` | 把 4 位立即数零扩展后装入 A。 |
| `0x2` | `LDA a` | `A = RAM[a]` | 从指定内存地址读取 8 位数据。 |
| `0x3` | `STA a` | `RAM[a] = A` | 把累加器写入指定内存地址。 |
| `0x4` | `ADD a` | `A = A + RAM[a]` | 执行 8 位加法，溢出位不保存。 |
| `0x5` | `SUB a` | `A = A - RAM[a]` | 执行 8 位二进制补码减法。 |
| `0x6` | `JMP a` | `PC = a` | 无条件跳转。 |
| `0x7` | `JZ a` | 如果 `A=0`，则 `PC=a` | 条件跳转使用 ZERO 标志。 |
| `0x8` | `HLT` | `HALT = 1` | 锁存停机状态并禁止内部时钟。 |
| `0x9`～`0xF` | 未定义 | 按 NOP 处理 | 仍执行公共取指步骤。 |

立即数和地址操作数都只有 4 位，范围为 `0x0` 到 `0xF`。

## 8. 内置测试程序

RAM 初始内容中预装了以下程序：

| 地址 | 机器码 | 指令 | 执行结果 |
|---:|---:|---|---|
| `0x0` | `0x13` | `LDI 3` | `A=3` |
| `0x1` | `0x4E` | `ADD E` | `A=A+RAM[E]=3+2=5` |
| `0x2` | `0x3F` | `STA F` | `RAM[F]=5` |
| `0x3` | `0x80` | `HLT` | CPU 停机 |
| `0xE` | `0x02` | 数据 2 | ADD 使用的数据 |
| `0xF` | `0x00` | 结果区 | 运行后变为 5 |

这个程序用于同时验证立即数装载、内存寻址、加法、内存写入和停机控制。

## 9. CONTROL 控制字

`CONTROL` 是 16 位控制 ROM 输出。某一位为 1，表示对应控制信号当前有效。

| 位 | 信号 | 作用 |
|---:|---|---|
| 0 | `PC_O` | PC 驱动公共总线 |
| 1 | `MAR_L` | BUS 装入 MAR |
| 2 | `MEM_O` | RAM 驱动公共总线 |
| 3 | `IR_L` | BUS 装入 IR |
| 4 | `PC_INC` | PC 加 1 |
| 5 | `IRLO_O` | IR 低 4 位零扩展后驱动总线 |
| 6 | `A_L` | BUS 装入 A |
| 7 | `A_O` | A 驱动公共总线 |
| 8 | `ALU_O` | ALU 结果驱动公共总线 |
| 9 | `SUB` | 选择 ALU 减法模式 |
| 10 | `MEM_W` | 把 A 写入 RAM |
| 11 | `PC_L` | BUS 装入 PC |
| 12 | 保留 | 当前未使用 |
| 13 | `HLT_SET` | 设置 HALT 锁存器 |
| 14 | 保留 | 当前未使用 |
| 15 | 保留 | 当前未使用 |

控制 ROM 使用 7 位地址：

```text
CONTROL ROM 地址 = opcode[3:0] + STEP[1:0] + ZERO
```

因此 JZ 可以根据 ZERO 标志选择不同的微指令。

## 10. 内部数据通路

MINI8 CPU 的主要模块如下：

| 模块 | 功能 |
|---|---|
| PC | 保存下一条指令地址，支持装载和递增 |
| MAR | 保存当前 RAM 地址 |
| IR | 保存当前指令 |
| A | 累加器，保存操作数和运算结果 |
| ALU | 完成 8 位加法和减法 |
| RAM | 16×8 位统一程序与数据存储器 |
| STEP | 产生 0～3 的微步骤 |
| Control ROM | 根据 opcode、STEP 和 ZERO 产生控制字 |
| HALT 锁存器 | 保存停机状态并控制内部时钟 |
| 三态总线驱动器 | 让 PC、RAM、IR 低位、A 或 ALU 分时驱动 BUS |

同一时刻只能有一个模块驱动公共总线，否则会产生总线冲突。控制 ROM 已按此规则安排各微步骤。

STA 的写入数据由 A 专线连接到 RAM 数据输入，公共总线负责其他数据传输。

## 11. 自动仿真测试

`scripts/test_mini8.py` 使用 LogicCircuit 的 `CircuitTester` API 自动完成以下操作：

1. 创建 `MINI8 CPU` 测试实例。
2. 设置 `CLK=0`、`RESET=1`。
3. 产生一个复位时钟脉冲。
4. 设置 `RESET=0`。
5. 最多运行 40 个时钟周期，检测 HALT。
6. 断言 `A=5`、`MEM_F=5`、`HALT=1`。

PowerShell 测试命令：

```powershell
$script = "F:\Users\Administrator\Documents\GitHub\DavidyanOS\scripts\test_mini8.py"
$run = "/run=exec(compile(open(r'$script', encoding='utf-8').read(), r'$script', 'exec'))"
& "C:\Program Files\LogicCircuit\LogicCircuit.exe" "F:\Users\Administrator\Documents\GitHub\DavidyanOS\电路项目.CircuitProject" $run
```

通过时，结果文件内容类似：

```text
PASS cycles=14 A=5 MEM_F=5 HALT=1
```

结果文件位置：

```text
C:\Users\ADMINI~1\AppData\Local\Temp\kilo\mini8_test.result
```

LogicCircuit 使用单实例窗口。执行自动测试时，测试脚本最后会调用 `System.Environment.Exit`，因此可能关闭已经打开的 LogicCircuit 窗口。需要继续查看电路时，应在测试完成后重新打开工程。

## 12. 重新生成电路

默认生成命令：

```powershell
python scripts/generate_mini8.py
```

如果 CPU 和学习面板已经存在，生成器会安全退出，不会重复添加。

强制重建命令：

```powershell
python scripts/generate_mini8.py --rebuild
```

`--rebuild` 会替换生成器管理的 MINI8 CPU 和学习面板内容。修改生成器后需要使用此命令更新 `.CircuitProject`。执行强制重建前应确认没有需要保留的手工 MINI8 电路修改。

## 13. 修改内置程序

初始 RAM 数据在 `scripts/generate_mini8.py` 的 `program` 字节串中定义。当前内容等价于：

```python
program = bytes((
    0x13,  # 0: LDI 3
    0x4E,  # 1: ADD E
    0x3F,  # 2: STA F
    0x80,  # 3: HLT
    0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00,
    0x00, 0x00,
    0x02,  # E: data 2
    0x00,  # F: result
))
```

修改程序的步骤：

1. 按指令格式计算每条指令的机器码。
2. 修改 `program`，确保总长度为 16 字节。
3. 运行 `python scripts/generate_mini8.py --rebuild`。
4. 打开 LogicCircuit，复位后单步执行。
5. 如果程序预期结果不再是 5，应同步修改 `scripts/test_mini8.py` 中的断言。

程序和数据共用 16 个 RAM 单元，应避免让程序覆盖仍需使用的数据，或让 STA 覆盖尚未执行的指令。

## 14. 常见问题

### RESET 后没有运行

确认 RESET 已关闭。RESET 保持高电平时，寄存器会持续处于清零状态。

### 点击 CLK 没有变化

检查 HALT 是否已经点亮。如果已经停机，需要先复位，不能只继续点击 CLK。

### LED 数值看起来相反

面板 LED 从上到下是 `bit0` 到 `bit7`，不是通常书写二进制时的 `bit7` 到 `bit0`。

### MEM_F 一直是 0

程序只有执行 `STA F` 后才会把结果写入地址 F。继续单步并观察 IR 是否依次出现 `0x13`、`0x4E`、`0x3F`、`0x80`。

### BUS 显示不稳定或全灭

BUS 只在某些控制步骤由 PC、RAM、IR、A 或 ALU 驱动。在没有模块输出时，总线可能处于未驱动状态，这不一定表示故障。

### 自动测试没有输出退出码

LogicCircuit 是 GUI 单实例程序，PowerShell 的 `$LASTEXITCODE` 可能为空。应以 `mini8_test.result` 中的 `PASS` 或 `FAIL` 为最终测试结果。

### 工程无法载入

先运行以下静态检查：

```powershell
python -c "from scripts import generate_mini8 as g; g.validate_xml(g.PROJECT.read_text(encoding='utf-8-sig')); print('XML validation PASS')"
```

如果静态检查失败，不要直接手工删除 GUID 或电路节点，应先检查生成器产生的元件 ID 和引用关系。

## 15. 当前限制

- CPU 数据宽度为 8 位。
- PC 和 MAR 为 8 位，但 RAM 只有 16 个单元，仅使用地址低 4 位。
- 指令操作数为 4 位，立即数范围只有 0～15。
- ADD 和 SUB 不保存进位、借位或溢出标志。
- 条件跳转目前只有 JZ，只检测累加器是否为零。
- `MEM_F` 固定监视地址 F，不是可选择地址的通用内存探针。
- 未定义操作码 `0x9`～`0xF` 按 NOP 处理。
