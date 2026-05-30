# Blueprint — ESP32 LEVEL2 Device Drivers

เอกสารนี้อธิบายโครงสร้างของ **class** ทั้งหมดในโฟลเดอร์ `include/*.h` ของโปรเจกต์ ESP32 LEVEL2
(วิเคราะห์จากซอร์สโค้ดจริง) ทุก class เป็น **header-only** (implement ภายใน header เลย)
และออกแบบให้ทำงานแบบ **non-blocking** ผ่านการเรียก `update()` ใน `loop()`

> Platform: `espressif32` / board `esp32doit-devkit-v1` / framework `arduino`
> ไลบรารีภายนอกที่ต้องใช้: **ModbusMaster** (ใช้โดย `DevPZEM` และ `DevXYMDSensor`)

---

## 1. ภาพรวม (Overview)

| ไฟล์ Header        | Class ที่นิยาม                      | หน้าที่                              | Hardware / Protocol                 |
|--------------------|-------------------------------------|-------------------------------------|-------------------------------------|
| `DevIsoInput.h`    | `DevIsoInput`                       | อินพุตแบบ isolated + debounce       | GPIO digital input                  |
| `DevSwitch.h`      | `DevSwitch`                         | ปุ่มกด/สวิตช์ + debounce            | GPIO digital input                  |
| `DevRelay.h`       | `DevRelay`, `DevRelayWithTimer`     | ควบคุมรีเลย์ (+ ตัวมี Timer)        | GPIO digital output                 |
| `DevPZEM.h`        | `DevPZEM`                           | มิเตอร์ไฟ AC (PZEM-016)             | Modbus RTU 9600 8N1 (ModbusMaster)  |
| `DevXYMDSensor.h`  | `DevXYMDSensor`                     | เซนเซอร์อุณหภูมิ/ความชื้น (XY-MD03) | Modbus RTU 9600 8N1 (ModbusMaster)  |

**รูปแบบการใช้งานร่วมกัน (Common usage pattern)**

```cpp
Device dev(...);          // 1. สร้าง object พร้อม config

void setup() {
    dev.begin();          // 2. ตั้งค่า pinMode / เปิด serial
    dev.onXxx(callback);  // 3. (เฉพาะ input/switch) ลงทะเบียน callback
}

void loop() {
    dev.update();         // 4. เรียกทุกรอบ loop เพื่อ debounce/poll
    if (dev.isActive()) { ... }
}
```

แนวคิดร่วมที่ทุก class ใช้:
- ใช้ `millis()` ในการจับเวลา (debounce / read interval) — **ไม่มี blocking delay ใน input class**
  *(แต่ `DevPZEM` มี `delay()` คั่นระหว่างคำสั่ง Modbus จริง)*
- Input/Switch รองรับโหมด **Active High / Active Low** ปรับได้
- รองรับ **callback** แบบ function pointer `void(*)()`
- มี event flag แบบ "เกิดครั้งเดียวต่อ 1 รอบ update()" (`wasActivated`, `wasPressed` ฯลฯ)

---

## 2. `DevIsoInput` — Isolated Digital Input

อ่านอินพุตดิจิทัล (เช่น opto-isolated input) พร้อม **debounce** + **edge detection** + **ตัวนับจำนวนครั้ง**
ค่า default เป็น **Active Low** (ใช้ `INPUT_PULLUP`)

### Constructor
```cpp
DevIsoInput(uint8_t gpioPin, bool activeHigh = false, unsigned long debounceMs = 50);
```
- `activeHigh = false` → ใช้ `INPUT_PULLUP` (active เมื่อสาย LOW)
- `activeHigh = true`  → ใช้ `INPUT` (ต้องมี pull-down ภายนอก)

### Public Methods
| Method                                  | คำอธิบาย                                        |
|-----------------------------------------|-------------------------------------------------|
| `virtual void begin()`                  | ตั้ง `pinMode` + อ่านสถานะเริ่มต้น              |
| `bool readRawState()`                   | อ่านค่า GPIO ดิบ (invert ให้ถ้าเป็น active low) |
| `virtual bool update()`                 | เรียกใน `loop()` — debounce + ตรวจ edge; คืน `true` ถ้าสถานะเปลี่ยน |
| `bool isActive() const`                 | สถานะปัจจุบัน active หรือไม่                    |
| `bool isInactive() const`               | ตรงข้ามกับ `isActive()`                         |
| `bool wasActivated() const`             | `true` เฉพาะรอบที่เพิ่งเปลี่ยนเป็น active (rising) |
| `bool wasDeactivated() const`           | `true` เฉพาะรอบที่เพิ่งเปลี่ยนเป็น inactive (falling) |
| `void onActive(void(*cb)())`            | ลงทะเบียน callback เมื่อ active                 |
| `void onInactive(void(*cb)())`          | ลงทะเบียน callback เมื่อ inactive               |
| `uint8_t getPin() const`                | คืนหมายเลขขา                                    |
| `unsigned long getActivationCount() const` | จำนวนครั้งที่ถูก activate                     |
| `unsigned long getLastActivationTime() const` | เวลา (ms) ที่ active ครั้งล่าสุด           |
| `void resetActivationCount()`           | รีเซ็ตตัวนับเป็น 0                              |
| `unsigned long getDebounceDelay() const`| อ่านค่า debounce ปัจจุบัน                      |
| `void setDebounceDelay(unsigned long ms)`| ตั้งค่า debounce                              |
| `String getStateText() const`           | คืน `"ACTIVE"` / `"INACTIVE"`                  |

### Protected Members
- **Config:** `pin`, `activeHigh`, `debounceDelay`
- **State:** `currentState`, `lastState`, `lastStableState`, `lastDebounceTime`
- **Event flags:** `activatedEvent`, `deactivatedEvent`
- **Counters:** `activationCount`, `lastActivationTime`
- **Callbacks:** `onActiveCallback`, `onInactiveCallback`

> หมายเหตุ: `begin`/`update` เป็น `virtual` และ member เป็น `protected` → ออกแบบมาให้ **inherit/override** ได้

---

## 3. `DevSwitch` — Push Button / Switch

จัดการปุ่มกดแบบ debounce + edge detection มี callback 3 แบบ: **press / release / click**
(*หมายเหตุ: เวอร์ชันนี้ยัง **ไม่มี** double-click หรือ long-press*) ค่า default เป็น Active Low

### Constructor
```cpp
DevSwitch(uint8_t gpioPin, bool activeHigh = false, unsigned long debounceMs = 50);
```

### Public Methods
| Method                              | คำอธิบาย                                          |
|-------------------------------------|---------------------------------------------------|
| `virtual void begin()`              | ตั้ง `pinMode` (pullup ถ้า active low) + อ่านสถานะเริ่มต้น |
| `bool readRawState()`               | อ่านค่า GPIO ดิบ                                  |
| `virtual bool update()`             | เรียกใน `loop()` — debounce + ยิง callback; คืน `true` ถ้าเปลี่ยนสถานะ |
| `bool isPressed() const`            | ปุ่มกำลังถูกกดอยู่หรือไม่                         |
| `bool isReleased() const`           | ปุ่มกำลังถูกปล่อยอยู่หรือไม่                      |
| `bool wasPressed() const`           | `true` เฉพาะรอบที่เพิ่งกด (rising edge)           |
| `bool wasReleased() const`          | `true` เฉพาะรอบที่เพิ่งปล่อย (falling edge)       |
| `void onPress(void(*cb)())`         | callback เมื่อกด                                  |
| `void onRelease(void(*cb)())`       | callback เมื่อปล่อย                               |
| `void onClick(void(*cb)())`         | callback เมื่อ click (กด→ปล่อย ครบรอบ)           |
| `uint8_t getPin() const`            | คืนหมายเลขขา                                      |
| `unsigned long getDebounceDelay() const` | อ่านค่า debounce                            |
| `void setDebounceDelay(unsigned long ms)`| ตั้งค่า debounce                            |

### Protected Members
- **Config:** `pin`, `activeHigh`, `debounceDelay`
- **State:** `currentState`, `lastState`, `lastStableState`, `lastDebounceTime`
- **Event flags:** `pressedEvent`, `releasedEvent`
- **Callbacks:** `onPressCallback`, `onReleaseCallback`, `onClickCallback`

> โครงสร้างเกือบเหมือน `DevIsoInput` แต่เปลี่ยน semantic จาก active/inactive → pressed/released
> และเพิ่ม callback `onClick` (ยิงตอนปล่อยปุ่ม)

### การต่อขาบนบอร์ด (Switch Pin Mapping)
สวิตช์บนบอร์ดมี 3 ตัว ทั้งหมดเป็น **active low** + มี **resistor pull-up 10kΩ ภายนอก** ติดตั้งแล้ว

| Switch | GPIO     | Active level | Pull-up           |
|--------|----------|--------------|-------------------|
| SW1    | `GPIO34` | Active Low   | External 10kΩ     |
| SW2    | `GPIO35` | Active Low   | External 10kΩ     |
| SW3    | `GPIO32` | Active Low   | External 10kΩ     |

```cpp
// active low → ส่ง activeHigh = false
DevSwitch sw1(34, false, 50);
DevSwitch sw2(35, false, 50);
DevSwitch sw3(32, false, 50);
```

> ⚠️ **GPIO34 และ GPIO35 เป็นขา input-only** (ไม่มี internal pull-up/pull-down ในตัว)
> จึง **จำเป็น** ต้องมี pull-up ภายนอก — ซึ่งบอร์ดนี้ติดตั้ง 10kΩ ไว้แล้ว จึงใช้งานได้ปกติ
> (`begin()` จะเรียก `INPUT_PULLUP` แต่ชิปจะ fallback เป็น `INPUT` เฉย ๆ บนขา input-only —
> ตัว pull-up ภายนอกทำหน้าที่แทน)
> GPIO32 เป็นขา GPIO ปกติ มี internal pull-up ในตัว (มี external 10kΩ เสริมก็ไม่มีปัญหา)

---

## 4. `DevRelay` + `DevRelayWithTimer` — Relay Output

ไฟล์นี้มี **2 class** (inheritance):

### 4.1 `DevRelay` (base class)
ควบคุมรีเลย์ ค่า default เป็น **Active Low** (`HIGH = OFF`, `LOW = ON`) เริ่มต้นที่สถานะ OFF

#### Constructor
```cpp
DevRelay(uint8_t gpioPin, bool activeLow = true);
```

#### Public Methods (ทั้งหมด `virtual` ยกเว้น 2 ตัวล่าง)
| Method                          | คำอธิบาย                                  |
|---------------------------------|-------------------------------------------|
| `virtual void begin()`          | ตั้ง `pinMode(OUTPUT)` + สั่ง `off()`     |
| `virtual void on()`             | เปิดรีเลย์ (`state = true`)               |
| `virtual void off()`            | ปิดรีเลย์ (`state = false`)               |
| `virtual void toggle()`         | สลับสถานะ                                 |
| `virtual void setState(bool)`   | กำหนดสถานะตรง ๆ (เรียก on/off)            |
| `virtual bool getState() const` | อ่านสถานะปัจจุบัน                         |
| `uint8_t getPin() const`        | คืนหมายเลขขา                              |
| `bool isActiveLow() const`      | โหมดเป็น active low หรือไม่               |

#### Protected Members
`pin`, `state`, `activeLow`

### 4.2 `DevRelayWithTimer : public DevRelay`
ขยายความสามารถ — เปิดรีเลย์พร้อม **Timer** ปิดอัตโนมัติแบบ non-blocking

#### Constructor
```cpp
DevRelayWithTimer(uint8_t gpioPin, bool activeLow = true);
```

#### Public Methods (เพิ่มเติมจาก base)
| Method                                  | คำอธิบาย                                       |
|-----------------------------------------|------------------------------------------------|
| `void onWithTimer(unsigned long duration)` | เปิดรีเลย์ + ตั้ง timer (ms)                 |
| `bool checkTimer()`                     | เรียกใน `loop()` — ปิดรีเลย์เมื่อหมดเวลา; คืน `true` ตอนที่เพิ่งปิด |
| `void cancelTimer()`                    | ยกเลิก timer (ไม่ปิดรีเลย์ทันที)              |
| `bool isTimerActive() const`            | timer กำลังทำงานอยู่หรือไม่                   |
| `unsigned long getRemainingTime() const`| เวลาที่เหลือ (ms)                             |

#### Private Members
`timerDuration`, `timerStart`, `timerActive`

> **สำคัญ:** ต้องเรียก `checkTimer()` ใน `loop()` เพื่อให้ timer ทำงาน (base `DevRelay` ไม่มี `update()`)

---

## 5. `DevPZEM` — AC Power Monitor (PZEM-016)

wrapper รอบไลบรารี **ModbusMaster** เพื่ออ่านมิเตอร์ไฟ AC รุ่น PZEM-016 ผ่าน Modbus RTU (9600 8N1)
ออกแบบให้ใช้กับโมดูล **MAX13487 (RS485 auto-direction)** และมี **Simulation Mode**
(หากต่อ sensor จริงไม่ได้ จะ fallback ไปสร้างข้อมูลจำลองอัตโนมัติ)

> สเปก PZEM-016: 80–260V AC, 0–100A (ใช้ CT ภายนอก), 0–23kW, slave address default `0x01`

### Free functions (ในไฟล์ header)
```cpp
void preTransmission();   // Serial.flush() ก่อนส่ง (MAX13487 auto-direction)
void postTransmission();  // delayMicroseconds(100) หลังส่ง
```
> ใช้เป็น callback ให้ ModbusMaster — เพราะ MAX13487 จัดการทิศทางเอง จึงแค่ flush/หน่วงเล็กน้อย

### Constructor
```cpp
DevPZEM(HardwareSerial* serial = &Serial, uint8_t addr = PZEM_DEFAULT_ADDR /* 0x01 */);
```

### Public Methods
| Method                              | คำอธิบาย                                            |
|-------------------------------------|-----------------------------------------------------|
| `bool begin()`                      | เริ่ม Modbus, ทดสอบอ่านแรงดัน 3 ครั้ง; ถ้าล้มเหลว → เข้า Simulation Mode (คืน `true` เสมอ) |
| `bool update()`                     | อ่านค่าทั้งหมด (throttle ทุก ~2 วินาที); ถ้าจำลองก็สร้างข้อมูลจำลอง |
| `bool resetEnergy()`                | สั่งรีเซ็ตพลังงานสะสมที่ register `0x0042`           |
| `bool isInitialized() const`        | เริ่มต้นแล้วหรือยัง                                 |
| `bool isDataValid() const`          | ข้อมูลล่าสุดใช้ได้หรือไม่                            |
| `bool isSimulationMode() const`     | กำลังอยู่ในโหมดจำลองหรือไม่                          |
| `uint8_t getSlaveAddress() const`   | Modbus address                                      |
| `float getVoltage()`                | แรงดัน (V) — คืน 0 ถ้า data ไม่ valid               |
| `float getCurrent()`                | กระแส (A)                                            |
| `float getPower()`                  | กำลังไฟฟ้า (W)                                       |
| `float getEnergy()`                 | พลังงาน (kWh — แปลงจาก Wh ภายใน)                     |
| `float getFrequency()`              | ความถี่ (Hz)                                         |
| `float getPowerFactor()`            | ค่าตัวประกอบกำลัง (0–1)                              |
| `uint16_t getAlarmStatus()`         | สถานะ alarm                                          |
| `void printData()`                  | พิมพ์ข้อมูลทั้งหมดทาง Serial                         |
| `String toJSON()`                   | สร้าง JSON string จากค่าล่าสุด                       |
| `void setSimulationBaseLoad(float watts)` | ตั้ง base load (W) สำหรับโหมดจำลอง            |

### Private Members & Helpers
- **Driver:** `ModbusMaster node`, `HardwareSerial* serial`, `slaveAddress`
- **State:** `initialized`, `dataValid`, `lastReadTime`, `readInterval (=2000ms)`
- **Simulation:** `simulationMode`, `simulationStartTime`, `baseLoad`
- **Data:** `voltage`, `current`, `power`, `energy`, `frequency`, `powerFactor`, `alarmStatus`
- **Helpers:** `uint32_t read32BitValue(uint16_t startReg)` (อ่าน 32-bit จาก 2 register, low-word first),
  `void generateSimulatedData()`

#### Modbus Register Map (Input Registers, FC 0x04)
| ค่า          | Register | ขนาด    | Scale  |
|--------------|----------|---------|--------|
| Voltage      | `0x0000` | 1 reg   | ×0.1   |
| Current      | `0x0001` | 2 reg   | ×0.001 |
| Power        | `0x0003` | 2 reg   | ×0.1   |
| Energy       | `0x0005` | 2 reg   | Wh     |
| Frequency    | `0x0007` | 1 reg   | ×0.1   |
| Power Factor | `0x0008` | 1 reg   | ×0.01  |
| Alarm Status | `0x0009` | 1 reg   | —      |
| Reset Energy | `0x0042` | write   | FC 0x06|

> ⚠️ `preTransmission`/`postTransmission` เป็น **free function ใน header** — หาก include ไฟล์นี้ในหลาย
> translation unit อาจชน "multiple definition" ได้ (ข้อสังเกตเชิงโครงสร้าง)

---

## 6. `DevXYMDSensor` — Temperature & Humidity (XY-MD03)

อ่านอุณหภูมิ/ความชื้นจากเซนเซอร์ **XY-MD03** ผ่าน **ModbusMaster** (RTU, 9600 8N1)
รองรับ **RS485 auto-direction** (ไม่ต้องใช้ขา DE/RE)

> Default: Slave ID = 1, 9600 8N1, Function Code 04 (Read Input Register)

### Constructor
```cpp
DevXYMDSensor(HardwareSerial* hwSerial, uint8_t slaveId = 1);
```

### Public Methods
| Method                                  | คำอธิบาย                                       |
|-----------------------------------------|------------------------------------------------|
| `void begin(unsigned long baudRate = 9600)` | เปิด Serial (`SERIAL_8N1`) + เริ่ม Modbus  |
| `bool update()`                         | อ่าน 2 register (อุณหภูมิ+ความชื้น); คืน `true` ถ้าสำเร็จ |
| `float getTemperature() const`          | อุณหภูมิ (°C)                                  |
| `float getHumidity() const`             | ความชื้น (%RH)                                |
| `bool isLastReadSuccess() const`        | การอ่านครั้งล่าสุดสำเร็จหรือไม่                |
| `unsigned long getLastReadTime() const` | เวลา (ms) ที่อ่านครั้งล่าสุด                   |
| `void printInfo() const`                | พิมพ์ข้อมูลทาง Serial                          |
| `void setSlaveID(uint8_t newSlaveId)`   | เปลี่ยน slave ID (re-begin Modbus)            |
| `uint8_t getSlaveID() const`            | อ่าน slave ID ปัจจุบัน                         |

### Private Members
- **Driver:** `ModbusMaster modbus`, `HardwareSerial* serial`, `slaveID`
- **Data:** `temperature`, `humidity`, `lastReadSuccess`, `lastReadTime`
- **Register constants:** `REG_TEMPERATURE = 0x0001`, `REG_HUMIDITY = 0x0002`

#### Modbus Register Map (Input Registers, FC 0x04)
| ค่า         | Register | Scale  |
|-------------|----------|--------|
| Temperature | `0x0001` | ÷10    |
| Humidity    | `0x0002` | ÷10    |

> ⚠️ `update()` **ไม่มี throttle ภายใน** (อ่านทุกครั้งที่เรียก) — ต่างจาก `DevPZEM`
> หากเรียกถี่ในทุก loop ควรหน่วงเวลาเองที่ผู้เรียก

---

## 7. สรุปเชิงสถาปัตยกรรม (Architecture Summary)

### กลุ่มตามชนิด I/O
- **Digital Input:** `DevIsoInput`, `DevSwitch` — โครงสร้างคล้ายกันมาก (debounce + edge + callback)
- **Digital Output:** `DevRelay` → ขยายเป็น `DevRelayWithTimer`
- **Serial / Modbus (ModbusMaster):** `DevPZEM`, `DevXYMDSensor`

### Design Patterns ที่พบ
1. **Header-only driver classes** — implement ทั้งหมดในไฟล์ `.h` (include guard `#ifndef`)
2. **Wrapper Pattern** — `DevPZEM` / `DevXYMDSensor` ห่อหุ้ม `ModbusMaster`
3. **Inheritance** — `DevRelayWithTimer` สืบทอด `DevRelay`; input class ใช้ `virtual`+`protected` รองรับการ extend
4. **Callback (Observer)** — input/switch รองรับ function-pointer callback (`void(*)()`)
5. **Edge detection** — flag แบบ read-and-clear ต่อรอบ update (`wasActivated`, `wasPressed`)
6. **Graceful fallback** — `DevPZEM` มี Simulation Mode อัตโนมัติเมื่อไม่มี sensor

### ข้อสังเกต / ความไม่สม่ำเสมอที่ควรรู้
| ประเด็น                       | รายละเอียด                                                                 |
|-------------------------------|---------------------------------------------------------------------------|
| Active-level convention ต่างกัน | input ใช้ `activeHigh` (default false), relay ใช้ `activeLow` (default true) |
| Throttle ใน `update()`        | `DevPZEM` มี (2s) แต่ `DevXYMDSensor` ไม่มี                               |
| `DevPZEM` มี `delay()` จริง    | คั่นระหว่างคำสั่ง Modbus → ไม่ non-blocking 100% ในโหมด sensor จริง        |
| คอมเมนต์ vs ชื่อรุ่น          | `DevXYMDSensor` คอมเมนต์ระบุ "XY-MD03" (โดยทั่วไปรุ่นนิยมคือ XY-MD02)      |
| Free functions ใน header      | `preTransmission`/`postTransmission` ใน `DevPZEM.h` เสี่ยง multiple-definition |
```
