# Breadboard Continuity Test (Using an LED as a Continuity Tester)

> Purpose: Before plugging any components into a new breadboard, verify which holes are connected and which are broken.
> The three most common breadboard faults are split power rails, loose internal spring clips stretched by thick pins, and oxidized/dead rows.
> Spending 5 minutes testing now saves two hours of doubting your code later.

---

## 1. Building the Tester

Parts: **1× green LED + 1× 110 Ω resistor + 2× jumper wires (as probes)**.

```
ESP32 3V3 ──[ 110Ω ]──▶|── Probe A ──( lights when touched )── Probe B ── GND
                      LED
```

- LED **long leg = anode (+)**, connected to the resistor; **short leg = cathode (−)**, connected to Probe A.
- 110 Ω gives maximum brightness; 1 kΩ also works, though it is dimmer in bright rooms.
- At 3.3 V, current is ~10 mA—safe for the LED and safe if both probes touch directly.
- **Do not hold both metal probe tips with your fingers simultaneously**—skin resistance can blur the reading.

### Self-Check (Do This First)

Touch Probe A directly to Probe B → **the LED must light up**.
If it does not, the LED polarity is reversed or the resistor is not seated properly. Fix that before testing the breadboard.

---

## 2. Breadboard Internal Layout (Expected Structure)

```
     a b c d e │ f g h i j          <- 5 holes per half-column, split by center trench
  1  ● ● ● ● ● │ ● ● ● ● ●
  2  ● ● ● ● ● │ ● ● ● ● ●
  ...                                  a~e connected within column; f~j connected within column
 30  ● ● ● ● ● │ ● ● ● ● ●
     ─────────────────────────
  Red Rail (+)  ──────────────────  <- Entire red rail connected (often split left/right)
  Blue Rail (−) ──────────────────  <- Entire blue rail connected (often split left/right)
```

**Expected**: Connected within each half-column, isolated across columns, isolated across the center trench; power rails continuous end-to-end (bridge with a jumper if split).

---

## 3. Test Items

### A. Power Rails (Red / Blue)

| ID | Test Points | Expected |
|---|---|---|
| A1 | Top red rail leftmost ↔ Top red rail rightmost | Connected |
| A2 | Top red rail leftmost ↔ Top red rail **middle** | Connected |
| A3 | Top blue rail leftmost ↔ Top blue rail rightmost | Connected |
| A4 | Bottom red rail leftmost ↔ rightmost | Connected |
| A5 | Bottom blue rail leftmost ↔ rightmost | Connected |

Interpretation:
- All light up → rails are continuous and ready for power distribution.
- A1 dark but A2 lit → **left and right halves are split** (common on full-size breadboards). This is a design feature, not a defect: bridge the center gap with a jumper wire or power both halves separately.

### B. 5-Hole Continuity Within Columns

Sample columns 1, 5, 10, 15, 20, 25, and 30, testing both ends of each half-column:

| ID | Test Points | Expected |
|---|---|---|
| B1 | Col `n` hole `a` ↔ Col `n` hole `e` (top half) | Connected |
| B2 | Col `n` hole `f` ↔ Col `n` hole `j` (bottom half) | Connected |

Interpretation: Mark any dark column with an ✗ on the chart below and **never use that column** (loose spring clips cause intermittent faults when bumped).

### C. Isolation Checks (Must Stay **OFF**)

| ID | Test Points | Expected |
|---|---|---|
| C1 | Col 1 hole `a` ↔ Col 2 hole `a` | **Open** |
| C2 | Col 1 hole `e` ↔ Col 1 hole `f` (across center trench) | **Open** |
| C3 | Any red rail hole ↔ Any blue rail hole | **Open** |

Interpretation: If the LED **lights up here, you have a hidden short**—do not use that board for power.

---

## 4. Record Sheet

Mark any dead positions so you avoid them during wiring:

```
Col #     1  2  3  4  5  6  7  8  9 10 11 12 13 14 15 ...
Top a-e   ·  ·  ·  ·
Bot f-j   ·  ·  ·  ·
```

(`·` = connected, `✗` = open)

---

## 5. Common Diagnoses

| Symptom | Meaning | Action |
|---|---|---|
| Entire rail dead, columns OK | Rail clip missing contact / decorative holes | Skip rails; wire 3V3/GND directly to columns |
| Ends of column connected, middle hole dead | Collapsed spring clip | Permanently avoid that hole |
| LED lights between adjacent columns | Internal short or solder bridge | Discard the breadboard |
| Probe lights reliably, but inserted module fails | Module pins too thin (< 0.5 mm) or loose clip | Connect female-to-male jumpers directly to module pins, bypassing breadboard |

---

## 6. Next Steps

1. Run **one wire each for 3V3 and GND** to the red/blue rails (bridge both halves if split).
2. Insert devices one by one: OLED → AHT20/BH1750 → DS18B20.
3. Run a serial self-test after each device—**add one component at a time** so any failure is immediately isolated.

> Lesson learned: Previously, debugging 0/4 devices took two days because half the time was spent guessing whether the breadboard or the wiring was at fault.
> This order proves the breadboard first, then the wiring, and only then suspects the code.
