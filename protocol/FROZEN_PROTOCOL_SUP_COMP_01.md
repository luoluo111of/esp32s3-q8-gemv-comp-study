# SUP-COMP-01 正式采集冻结协议（Pre-Formal Freeze）

- 协议 ID：`SUP-COMP-01`
- 冻结日期：2026-12-02（UTC）
- 工作区：`<PACKAGE_ROOT>`
- 适用阶段：正式（formal）推理采集；**不适用于 pilot 数据再分析**
- 权威文件：
  - 冻结赛程：`protocol/formal_schedule.json`（SHA-256 `a92568b2378e86b50aa3fdbf520e6cc51c85d3f56046c0804337796b583559b5`）
  - 文件锁：`protocol/protocol_lock.json`
  - 采集器：`scripts/run_formal_session.py`
  - 解析/统计：`scripts/parse_and_analyze.py`
- 本协议一经冻结，**不得依据正式结果进行任何事后修改**。

---

## 1. Pilot 审计结论（8/8 PASS，已隔离）

Pilot 原始日志、meta、analysis 全部封存在 `logs/pilot/`，只读，不参与正式推理、不进入正式统计。
Pilot 的复位方式统一记录为 **`software_flash_reset_pilot_only`**（esptool/PlatformIO 烧录 + 串口 RTS 复位，`physical_power_cycle = false`）；固件自报 `POWERON` 仅作为日志字段原样保留，**不视为物理断电**。

**隔离硬规则：`logs/pilot/` 与 `logs/formal/` 永不混合；正式分析只读取 `logs/formal/`。Pilot 数据绝不并入正式 inference 或正式统计。**

### 1.1 逐 boot 结果

| Boot | Config | Round | WL order | UTC start → end | Wall (s) | Acquire RC | Parser RC | Checks | Reset method | FW reset reason |
|---:|---|---:|---:|---|---:|---:|---:|---|---|---|
| 0 | C2_O3 | 0 | 0 | 02:41:52 → 02:44:13 | 141 | 0 | 0 | PASS | `software_flash_reset_pilot_only` | POWERON |
| 1 | C1_O3 | 0 | 0 | 02:44:32 → 02:46:59 | 147 | 0 | 0 | PASS | `software_flash_reset_pilot_only` | POWERON |
| 2 | C0_Os | 0 | 0 | 02:47:03 → 02:49:42 | 159 | 0 | 0 | PASS | `software_flash_reset_pilot_only` | POWERON |
| 3 | C0_O3 | 0 | 0 | 02:49:46 → 02:52:13 | 147 | 0 | 0 | PASS | `software_flash_reset_pilot_only` | POWERON |
| 4 | C0_O3 | 1 | 1 | 02:52:16 → 02:54:44 | 148 | 0 | 0 | PASS | `software_flash_reset_pilot_only` | POWERON |
| 5 | C1_O3 | 1 | 1 | 02:54:47 → 02:57:14 | 147 | 0 | 0 | PASS | `software_flash_reset_pilot_only` | POWERON |
| 6 | C2_O3 | 1 | 1 | 02:57:17 → 02:59:38 | 141 | 0 | 0 | PASS | `software_flash_reset_pilot_only` | POWERON |
| 7 | C0_Os | 1 | 1 | 02:59:41 → 03:02:21 | 160 | 0 | 0 | PASS | `software_flash_reset_pilot_only` | POWERON |

- 总计：8/8 PASS；pilot 总耗时 1229 s（20 min 29 s）；8 个 boot wall time 合计 1190 s。
- 每个 boot：acquire RC = 0，parser RC = 0，0 个失败检查。

### 1.2 绝对延迟（ms；每格 n = 2 boots × 12 measured blocks = 24；± 为 24 个 block 的总体 SD）

| Config | Workload | A1U1 | A1U8 | Q8U8 |
|---|---|---:|---:|---:|
| C0_Os | C37 | 943.273 ± 0.012 | 705.776 ± 0.013 | 714.083 ± 0.013 |
| C0_Os | C64 | 1714.553 ± 0.016 | 1303.719 ± 0.010 | 1318.097 ± 0.017 |
| C0_O3 | C37 | 777.519 ± 0.009 | 668.884 ± 0.010 | 689.786 ± 0.010 |
| C0_O3 | C64 | 1406.797 ± 0.010 | 1218.872 ± 0.014 | 1255.023 ± 0.013 |
| C1_O3 | C37 | 777.508 ± 0.010 | 668.871 ± 0.011 | 689.771 ± 0.014 |
| C1_O3 | C64 | 1406.776 ± 0.010 | 1218.855 ± 0.012 | 1255.006 ± 0.009 |
| C2_O3 | C37 | 664.046 ± 0.010 | 663.113 ± 0.016 | 682.222 ± 0.010 |
| C2_O3 | C64 | 1202.314 ± 0.013 | 1200.693 ± 0.012 | 1233.765 ± 0.013 |

数值为 `total_us / 1000`；完整精度见 `logs/pilot/pilot_summary.json` → `absolute_latency_ms`。

### 1.3 配对延迟缩减（Δ = arm − baseline，负值 = 更快；% = 配对 ratio 均值 − 1）

| Config | WL | A1U8−A1U1 (ms) | A1U8−A1U1 (%) | Q8U8−A1U1 (ms) | Q8U8−A1U1 (%) | A1U8−Q8U8 (ms) | A1U8−Q8U8 (%) |
|---|---|---:|---:|---:|---:|---:|---:|
| C0_Os | C37 | −237.498 | −25.1780 | −229.190 | −24.2973 | −8.308 | −1.1634 |
| C0_Os | C64 | −410.833 | −23.9615 | −396.456 | −23.1230 | −14.377 | −1.0908 |
| C0_O3 | C37 | −108.635 | −13.9720 | −87.733 | −11.2837 | −20.902 | −3.0302 |
| C0_O3 | C64 | −187.925 | −13.3584 | −151.774 | −10.7886 | −36.151 | −2.8805 |
| C1_O3 | C37 | −108.637 | −13.9724 | −87.737 | −11.2844 | −20.900 | −3.0299 |
| C1_O3 | C64 | −187.921 | −13.3583 | −151.770 | −10.7885 | −36.151 | −2.8805 |
| C2_O3 | C37 | −0.934 | −0.1406 | +18.176 | +2.7371 | −19.109 | −2.8010 |
| C2_O3 | C64 | −1.622 | −0.1349 | +31.450 | +2.6158 | −33.072 | −2.6806 |

### 1.4 数值一致性与 logits digest（全部 4 个 config）

比较单元：2 rounds × 2 workloads × 12 measured blocks × 4 configs = **192 arm-cells/arm**。

| Workload | Arm | Digest（4 个 config 完全一致） |
|---|---|---|
| C37 | A1U1 | `AA0F1B3C` |
| C37 | A1U8 | `AA0F1B3C` |
| C37 | Q8U8 | `59C89A75` |
| C64 | A1U1 | `5AE19B27` |
| C64 | A1U8 | `5AE19B27` |
| C64 | Q8U8 | `8802A381` |

- `A1U1 == A1U8`：**192/192** cells；`Q8U8 != A1U1`：**192/192** cells。
- 每个 config × workload：`top1_agree = 24/24` blocks；`max_abs_diff_mean` = 4×10⁻⁶（C37）/ 5×10⁻⁶（C64）；`rel_l2_mean` = 1.6×10⁻⁷（C37）/ 1.5×10⁻⁷（C64），`rel_l2_max` = 1.6×10⁻⁷。
- Top-1 / top-2 logits：全部 measured run 均为 **432 / 426**（每 config × workload 72/72 runs）。
- 4 个 config 在每个 workload 内 digest 完全一致；无 config 相关数值分歧。

### 1.5 实际 `operators_int8.cpp` 编译优化标志

以下为 `artifacts/build_manifest.json` 中每个 config 的 `operators_int8.cpp` 实际编译命令里的优化相关标志（按命令行顺序；重复时后者生效）：

| Config | 实际优化标志 | 生效语义 |
|---|---|---|
| `C0_Os` | `-O3 -fno-unroll-loops -Os` | 最终 `-Os`；禁用循环展开（framework `-Os` 桥接组） |
| `C0_O3` | `-O3 -fno-unroll-loops` | 真 `-O3`；禁用循环展开 |
| `C1_O3` | `-O3` | 真 `-O3`；未显式禁用/开启展开（默认） |
| `C2_O3` | `-O3 -funroll-loops` | 真 `-O3`；启用循环展开 |

四个 config 共同标志包括 `-mfix-esp32-psram-cache-issue`、`-DTINYLLM_Q8_KERNEL_MODE=8`、`-DTINYLLM_THREE_ARM_EXPERIMENT=1`、`-DTINYLLM_TA_FORMAL_M=1`、`-DSCI_EXPERIMENT_ID=15`，以及各自的 `-DSUP_COMP01_CONFIG_ID=\"<config>\"`。完整命令行见 `artifacts/build_manifest.json`。

### 1.6 未解决工程问题：0

- 0 invalid rows；8/8 boot 的 `SCI_TM_END` 均为 `valid_rows=112, invalid_rows=0, structure_complete=1, measured_gate_pass=1, gate_pass=1`。
- 0 `SCI_TM_ABORT`；0 watchdog / WDT / PANIC / BROWNOUT token。
- RUN 行 **896/896** 带 `OK`；BLOCK 行 **224/224** 带 `OK`。
- CCOUNT wraps per boot：6, 6, 7, 6, 6, 6, 6, 7，全部通过 mod-2³² closure。
- 最大 warm-up residual drift：**0.027 ms = 0.0021%**；无系统性升温趋势。
- `C0_Os` 对原 formal-M 桥接：绝对延迟差 **+0.26% 至 +0.33%**；A1U8/A1U1 ratio pilot 0.748220/0.760384（C37/C64）vs formal-M 0.748060/0.760248，缩减率一致到 0.02 个百分点以内；数值签名一致，桥接判定 **PASS**。

| WL | Arm | Pilot (ms) | Formal-M (ms) | Δ (ms) | Δ (%) |
|---|---|---:|---:|---:|---:|
| C37 | A1U1 | 943.273 | 940.7 | +2.573 | +0.2735 |
| C37 | A1U8 | 705.776 | 703.7 | +2.076 | +0.2950 |
| C37 | Q8U8 | 714.083 | 711.7 | +2.383 | +0.3348 |
| C64 | A1U1 | 1714.553 | 1710.1 | +4.453 | +0.2604 |
| C64 | A1U8 | 1303.719 | 1300.1 | +3.619 | +0.2784 |
| C64 | Q8U8 | 1318.097 | 1313.9 | +4.197 | +0.3194 |

- 结论：**0 个未解决工程问题**，允许进入正式采集。

---

## 2. 冻结的 4-Config 平衡赛程

权威文件：`protocol/formal_schedule.json`；生成器：`SUP-COMP-01 generate_schedule.py v2 (4-config factorial)`；seed = **20261201**。

- 设计：**3 个平衡 4×4 Latin squares**，每个 square 覆盖 4 轮，共 **12 rounds × 4 configs = 48 boots**；每个 square 内两种 workload order 各 2 轮。
- 每个 config：**n = 12 boots**。
- 每个 config 在 4 个 slot（0-based `config_position`）的出现次数：**{0: 3, 1: 3, 2: 3, 3: 3}**。
- 每个 config 的 workload order：`C37->C64`（`wl_order=0`）**6** 次；`C64->C37`（`wl_order=1`）**6** 次。
- 每个 round 内 4 个 config 各一次；每个 boot 的 `order_table` 为长度 12 的回文置换（0..5 各两次），对应 12 个 measured blocks。
- Boot 编号固定为 `0..47`，与 `formal_schedule.json → boots[].boot_index` 一一对应；**不得重排、不得重新生成、不得按结果筛选**。

---

## 3. 预指定统计分析规则

### 3.1 Boot 级指标

对 boot \(b\)、config \(c\)、workload \(w\)：

- \(d_{bcw} = \frac{1}{12}\sum_{m=1}^{12}\left(T^{A1U8}_{bcwm} - T^{A1U1}_{bcwm}\right)\)，单位 **µs**。
- \(r_{bcw} = \frac{1}{12}\sum_{m=1}^{12}\left(T^{A1U8}_{bcwm} / T^{A1U1}_{bcwm}\right)\)，无量纲比值。
- \(m\) 为 12 个 measured blocks；warm-up blocks 不进入统计。

### 3.2 四个 primary endpoints

1. `C1_O3 / C37`
2. `C1_O3 / C64`
3. `C2_O3 / C37`
4. `C2_O3 / C64`

每个 endpoint：对 12 个 boot 的 \(d_{bcw}\) 与 \(r_{bcw}\) 求均值，并给出：

- 双侧 **95% Student t 区间**，`df = 11`；
- 双侧 **98.75% Bonferroni 区间**，`df = 11`（4 个 primary tests，family-wise α = 0.05，单测 α = 0.05/4 = 0.0125）。

主结论以 Bonferroni 区间为准；95% 区间仅作补充展示。不得因区间跨 0 或结果方向改变 endpoint 定义、删点或更换 contrast。

### 3.3 Secondary endpoints 与分层

- `C0_Os` vs `C0_O3` 桥接（contrast `A1U8-A1U1`），用于 framework `-Os` 与真 `-O3` 的对照；
- `A1U8-Q8U8`；
- 按 `order`（measured block 的 `order_id` / 排列顺序）分层；
- 按 `position`（config 在 round 内的 `config_position`，0..3）分层。

Secondary 与分层结果只作解释性报告，不改变 primary 结论。

### 3.4 禁止事项

**不得**在查看正式结果后修改：endpoint 集合、contrast 方向、区间置信水平、Bonferroni family size、排除规则、统计单位（boot-level vs block-level）或 schedule。所有偏离只能作为事后探索性分析单独标注，不能替换预指定主分析。

---

## 4. 冻结的失败、离群与重跑规则

### 4.1 失败判定

一个 formal attempt 判为 FAIL，当且仅当出现以下任一情况：

- 烧录/身份校验失败（BIN SHA-256 与冻结 schedule 不符，或 esptool verify 失败）；
- 串口未出现 `SCI_TM_READY`、CFG ACK 缺失/不匹配、`SCI_TM_ABORT`、或未在超时内出现 `SCI_TM_SESSION_END`；
- `parse_and_analyze.py` 退出码非 0，或任一 mandatory check 失败（结构、时钟闭合、probe-off、finite logits、digest、计数等）；
- 人工断电确认未完成（未输入 `YES`）或无法恢复串口。

FAIL 的原始日志、meta、flash 日志**原样保留，不得覆盖、不得删除、不得截断**。

### 4.2 重跑与链接

- 每个重跑 attempt 必须记录 `rerun_of_boot` 与 `rerun_of_attempt`，并保留失败 attempt 的原始日志路径与失败原因；
- 重跑使用递增的 `attempt = N+1`，文件名包含 `_att<N>_`；
- 恢复会话时优先自动重跑 `failed_needs_rerun` 的 boot，再继续 `pending` boot；
- 必须报告：总失败 attempt 数、总重跑 attempt 数、每个失败/重跑链接。

### 4.3 离群值

- **不按数值大小剔除任何结构性有效的慢 run**；所有通过 mandatory gates 的 run 均保留在 primary analysis 中。
- 只有结构性无效（fail 判定）才进入重跑流程；不得把“慢”当作失败或离群值。
- 任何 top-1 logits、top-2 logits、logits digest 与 pilot/formal-M 预期不一致的情况，必须如实报告，**不得删除或静默修正**。

### 4.4 物理断电与固定间隔

- 正式 boot 必须由人工物理断开板卡电源，并显式输入 `YES` 确认；`COM` 口消失只是辅助证据，**USB 断开本身不能证明板卡已断电**。
- 每次断电保持 **固定 60 s**（`fixed_power_off_interval_sec = 60`）；该固定间隔**不是热平衡声明**，不得表述为 thermal equilibrium。
- 记录 `reset_method = "physical_power_cycle_human_confirmed"`、`power_off_human_confirmed = true`、`usb_disconnect_not_sole_proof_note`、`com_port_dropped`、`power_off_utc`、`power_on_utc`、`power_off_duration_s`。

---

## 5. 启动前硬门禁

正式采集器 `scripts/run_formal_session.py` 在启动时必须逐项校验 `protocol/protocol_lock.json` 中的 SHA-256：

1. `protocol/formal_schedule.json`
2. `artifacts/C0_Os/firmware.bin`
3. `artifacts/C0_O3/firmware.bin`
4. `artifacts/C1_O3/firmware.bin`
5. `artifacts/C2_O3/firmware.bin`
6. `firmware/src/operators_int8.cpp`
7. `firmware/include/operators_int8.h`
8. `scripts/parse_and_analyze.py`

任一文件缺失或哈希不符：**立即中止，禁止任何 formal boot**。所有正式日志、meta、analysis、state 只能写入 `logs/formal/`；采集器拒绝写入 `logs/pilot/`。

---

**冻结签字（工程侧）：** SUP-COMP-01 Pre-Formal Freeze, 2026-12-02 UTC。此后仅执行、不修改。
