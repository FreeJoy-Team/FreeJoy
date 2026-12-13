# FreeJoy Project Overview & AI Technical Guide

## 🎯 Overview
**FreeJoy** is an open-source, high-performance, and highly configurable joystick/gamepad controller based on the **STM32F103C8** (Blue Pill) microcontroller. It transforms a standard MCU board into a sophisticated USB HID device for flight sims, racing rigs, and DIY gaming hardware.

## 🏗️ Architecture & Structure
The project follows a modular embedded architecture:

### 1. Root Directory Layout
*   `/application`: **CORE LOGIC**. Contains the main engine, input processing, and USB communication.
*   `/Drivers`: **HAL/LL**. Includes STM32 Standard Peripheral Library (StdPeriph) and USB FS Device Driver.
*   `/MDK-ARM`: Build environment for **Keil uVision 5**.
*   `/armgcc`: Build environment for **GCC/Make**.
*   `/bootloader`: Independent bootloader for firmware updates.
*   `/utils`: Python/shell scripts for development helpers.

### 2. Core Application Components (`/application`)
*   **`main.c`**: System initialization, configuration loading from Flash, and the background UI loop.
*   **`periphery.c`**: Peripheral manager. Handles GPIO mapping, Timers (PWM, system ticks), and Bus initialization (SPI, I2C).
*   **`config.c`**: Manages the persistent state using Flash memory for storing `dev_config_t`.
*   **Input Handling**:
    *   `analog.c`: ADC sampling, filtering (over-sampling), and curve shaping.
    *   `buttons.c`: Debouncing (software-based) and matrix scanning.
    *   `encoders.c`: Incremental encoder processing.
    *   `shift_registers.c`: Support for 74HC165/CD4021 input expansion.
*   **Sensors Support**: Implementation for TLE5010/11/12, MLX90363/93, AS5048, AS5600, ADS1115, etc.
*   **USB Stack**: Custom HID implementation (`usb_desc.c`, `usb_prop.c`, etc.) defining the joystick report descriptor.

## 🗝️ Key Technical Concepts for AI
*   **Configuration Structure**: The central data structure is `dev_config_t` (defined in `common_types.h`). It contains EVERY setting for the device (pin mappings, calibration, etc.).
*   **Data Flow**:
    1.  `TIM2` interrupt (2kHz) triggers periodic sampling.
    2.  Inputs are read via `analog.c`, `buttons.c`, etc.
    3.  Data is transformed (calibration, deadbands, curves).
    4.  Logic state is packaged into a `joy_report_t`.
    5.  USB core sends the report to the Host.
*   **Hardware Mapping**: GPIOs are dynamically assigned to functions (Buttons, Axes, PWM) based on the current configuration stored in Flash.
*   **External Configurator**: The device is designed to be configured "on-the-fly" via a companion Qt-based application using proprietary HID reports (Config reports).

## 🛠️ Build & Flash
*   **Primary Toolchain**: Keil uVision 5 (Project in `/MDK-ARM`).
*   **Alternative Toolchain**: GCC (Makefile in `/armgcc`).
*   **Memory Map**: Firmware typically starts at `0x08002000` (allowing space for the bootloader).

## 💡 Implementation Notes for AI
When modifying this codebase, ensure that:
1.  Interrupt latency is kept low (especially `TIM2`).
2.  Any new configuration parameter is added to `dev_config_t` cautiously to maintain backward compatibility if possible.
3.  New sensors should follow the pattern in `periphery.c` and have their own `.c/.h` driver file.
