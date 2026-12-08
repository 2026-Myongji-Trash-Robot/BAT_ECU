# BAT ECU (Battery Monitoring & Power Distribution)

A STM32G473-based battery monitoring ECU for an autonomous park-cleaning robot.
Measures pack voltage, current, power, energy and temperature, distributes 36 V / 12 V / 5 V rails, and reports battery status over CAN. Self-designed PCB, schematics, and firmware. (Capstone Project)

---

<p align="center">
  <img src="_Images/BAT_Board.jpg" width="460">
  <img src="_Images/BAT_PCB_Top.png" width="260">
</p>

---

## Features

- **Battery Monitoring**: Pack voltage (resistor divider + ADC), current / power / energy / charge (INA228, 20-bit)
- **Temperature Sensing**: NTC thermistor (10 kΩ) on the 36 V power path, 3rd-order polynomial conversion
- **Power Distribution**: 36 V battery input → 36 V ×2, 12 V ×2, 5 V outputs on one board
- **CAN Interface**: FDCAN1, Classic CAN at 500 kbps, battery status frame every 100 ms
- **Fault Detection**: Overvoltage, undervoltage, overcurrent, over/under temperature, INA228 comm fail

### Status

| Feature | Status |
|---------|--------|
| Battery voltage sensing (ADC + DMA) | Done |
| NTC temperature sensing | Done |
| INA228 current / power / energy / charge | Done |
| CAN status TX (0x310) | Done |
| Fault detection (OV / UV / OC / OT / UT) | Done |
| SOC estimation | In progress |

---

## Repository Structure

```
BAT_ECU/
├── FW/
│   ├── G473_test/                 # STM32CubeIDE project (BAT ECU firmware)
│   │   ├── Core/
│   │   │   ├── Inc/
│   │   │   │   ├── ina228.h
│   │   │   │   └── main.h
│   │   │   └── Src/
│   │   │       ├── ina228.c
│   │   │       └── main.c
│   │   ├── Drivers/
│   │   └── G473_test.ioc
│   ├── ina229/                    # INA228 driver + datasheet mapping doc
│   └── themistor/                 # NTC R-T calculation table
├── HW/
│   ├── BAT_ECU_PCB_V1/            # KiCad project, Gerber, BOM, CPL
│   └── datasheet/
└── _Images/
```

---

## Bill of Materials (BOM)

| Component | Model |
|-----------|-------|
| MCU | STM32G473CEU6 |
| Power Monitor | INA228 (I²C, 20-bit) |
| Shunt Resistor | 2 mΩ (2512) |
| CAN Transceiver | SN65HVD230 |
| Buck Converter (36 V → 12 V) | TPS54360DDA |
| LDO (12 V → 5 V) | LM2940IMP-5.0 |
| LDO (5 V → 3.3 V) | LM1117GSF-3.3 |
| NTC Thermistor | NTCS0603E3103FLT (10 kΩ) |
| Crystal | 16 MHz (3225) |
| Power Connector | AMASS XT60PW-M |

Full BOM: [HW/BAT_ECU_PCB_V1/BAT_ECU_BOM.csv](HW/BAT_ECU_PCB_V1/BAT_ECU_BOM.csv)

---

## Hardware

### PCB

| Board | Size | Layers | Design Files |
|-------|------|--------|--------------|
| BAT ECU | 80 × 100 mm | 4 | [HW/BAT_ECU_PCB_V1/](HW/BAT_ECU_PCB_V1/) |

<p align="center">
  <img src="_Images/BAT_PCB_Top.png" width="260">
  <img src="_Images/BAT_PCB_Inner.png" width="260">
</p>

### Power Tree

```
 Battery (10S Li-ion, 36 V nominal)
   │  XT60 (J1)
   ▼
 Shunt 2 mΩ (INA228) ──► 36 V Out ×2 (XT60, J2 / J6)
   │
   ├─► TPS54360 Buck ──► 12 V Out ×2 (Wago, J3 / J9)
   │        │
   │        └─► LM2940 LDO ──► 5 V Out (Wago, J4)
   │                 │
   │                 └─► LM1117 LDO ──► 3.3 V (MCU, CAN, INA228)
```

### Buck Converter (TPS54360, 36 V → 12 V)

<p align="center">
  <img src="_Images/BAT_Buck_SCH.jpg" width="720">
</p>

| Parameter | Value |
|-----------|-------|
| Input | 36 V (10S Li-ion) |
| Output | 12 V (R5 = 118 kΩ, R6 = 8.45 kΩ, V_FB = 0.8 V) |
| Switching Frequency | ≈ 544 kHz (R_T = 178 kΩ) |
| Inductor | 33 µH |
| Output Capacitor | 22 µF × 2 + 100 nF |
| Input Capacitor | 1200 µF + 10 µF × 2 + 100 nF |
| Compensation | R = 12 kΩ, C = 22 nF, C_HF = 47 pF |
| Catch Diode | B560C-13-F (60 V / 5 A) |

#### PSpice Simulation

Verified with the TI TPS54360 PSpice transient model before layout (load: 20 Ω, 0.6 A).

<p align="center">
  <img src="_Images/BAT_Buck_PSpice.png" width="620">
</p>

| Startup (0 ~ 10 ms) | Steady State (4.0 ~ 4.1 ms) |
|:---:|:---:|
| <img src="_Images/BAT_Buck_Sim_Startup.jpg" width="400"> | <img src="_Images/BAT_Buck_Sim_Steady.jpg" width="400"> |

| Result | Value |
|--------|-------|
| Output Voltage | ≈ 12 V |
| Load Current | ≈ 0.6 A (ripple < 10 mA) |
| Soft-start | Reaches steady state in ≈ 2.7 ms, no overshoot |

### Current Sensing (INA228)

<p align="center">
  <img src="_Images/BAT_INA228_SCH.png" width="500">
</p>

| Parameter | Value |
|-----------|-------|
| I²C Address | 0x40 (A0 = A1 = GND) |
| ADC Range | ±40.96 mV (ADCRANGE = 1) |
| Shunt | 2 mΩ |
| Max Current | 15 A |
| Current LSB | 30 µA |
| SHUNT_CAL | 3146 (0xC4A) |

Every register setting and conversion formula is mapped to the TI datasheet in [FW/ina229/README_DATASHEET_MAPPING.md](FW/ina229/README_DATASHEET_MAPPING.md).

### Pin Map

| Function | Peripheral | Pin |
|----------|------------|-----|
| NTC Temperature | ADC1_IN1 | PA0 |
| Battery Voltage (82 k / 4.99 k divider) | ADC1_IN2 | PA1 |
| INA228 SCL / SDA | I2C1 | PA15 / PB9 |
| CAN RX / TX | FDCAN1 | PA11 / PA12 |
| Debug UART TX / RX (115200) | USART2 | PA2 / PA3 |
| Status LED (toggles on CAN TX) | GPIO | PB12 |

---

## Software

### System Diagram

```
  ┌────────────┐   Battery voltage (ADC1 CH2)   ┌──────────────────────┐
  │  Divider   │ ─────────────────────────────► │                      │
  └────────────┘                                │                      │
  ┌────────────┐   Temperature (ADC1 CH1)       │     STM32G473CE      │   CAN 0x310 STATUS   ┌──────────┐
  │    NTC     │ ─────────────────────────────► │                      │ ───────────────────► │  ROS2 /  │
  └────────────┘                                │  10 ms : sensing     │      (100 ms)        │ Main ECU │
  ┌────────────┐   V / I / P / E / Q (I2C1)     │  100 ms: CAN TX      │                      └──────────┘
  │   INA228   │ ─────────────────────────────► │                      │
  └────────────┘                                └──────────────────────┘
```

### Architecture

Bare-metal, single loop with a TIM1 1 ms timebase that raises task flags. ADC runs in circular DMA mode.

| Task Period | Content |
|-------------|---------|
| 1 ms ISR (TIM1) | Timebase, task flag generation |
| 10 ms | Battery voltage + NTC (ADC1 DMA), INA228 read-all, fault check |
| 100 ms | CAN status TX (0x310), status LED toggle |

### Fault Thresholds

| Fault | Condition | Bit |
|-------|-----------|-----|
| Overvoltage | > 42.5 V | 0x01 |
| Undervoltage | < 30.0 V (3.0 V/cell) | 0x02 |
| Overcurrent | \|I\| > 20 A | 0x04 |
| Over temperature | > 60 °C | 0x08 |
| Under temperature | < −10 °C | 0x10 |
| INA228 comm fail | I²C read error | 0x20 |

Detailed bits are internal (debug). On CAN, any fault is reported as `is_error = 1`.

### CAN Frame Format (500 kbps, Classic CAN)

**TX: ECU → ROS2 (100 ms)**, big-endian

| ID | DLC | Byte | Content |
|----|-----|------|---------|
| 0x310 BAT_STATUS | 8 | B[0:1] | Current: int16, LSB = 0.001 A |
| | | B[2:3] | Voltage: int16, LSB = 0.1 V |
| | | B[4] | Temperature: int8, LSB = 1 °C |
| | | B[5] | SOC: int8, LSB = 1 % |
| | | B[6] | Error flag (0 = OK, 1 = Error) |
| | | B[7] | Sequence counter (uint8, rollover) |

### CAN Bus Measurement

Battery status frames (0x310, 500 kbps) captured on the bus with an oscilloscope.

<p align="center">
  <img src="_Images/BAT_CAN_Scope.jpg" width="500">
</p>

### Live Test

Measured values and the packed CAN payload, checked in STM32CubeIDE Live Expressions.

<p align="center">
  <img src="_Images/BAT_LiveTest.png" width="450">
</p>

---

## Build

**Requirements:** [STM32CubeIDE](https://www.st.com/en/development-tools/stm32cubeide.html)

```
1. File → Import → Existing Projects into Workspace
2. Select: FW/G473_test
3. Build (Ctrl+B) → Flash via ST-Link (SWD header J7)
```

### Key Config (`main.c`)

| Macro | Default | Description |
|-------|---------|-------------|
| `TEST` | `0` | `0` = normal (CAN TX) / `1` = CAN RX test |
| `CAN_ID_BAT_STATUS` | `0x310` | Battery status frame ID |
| `PERIOD_ADC_MS` | `10` | Sensing period |
| `PERIOD_CAN_TX_MS` | `100` | CAN TX period |
| `BAT_VOLT_MAX` / `BAT_VOLT_MIN` | `42.5` / `30.0` | Voltage limits [V] |
| `BAT_CURR_MAX` | `20.0` | Current limit [A] |
| `BAT_TEMP_MAX` / `BAT_TEMP_MIN` | `60.0` / `-10.0` | Temperature limits [°C] |

---

Copyright (c) 2026 Ahn Jaewon
