# SPDX-License-Identifier: CERN-OHL-P-2.0
"""Evapo controller, board revision A: the cost-down 24 VAC irrigation controller.

One board, two builds: the base design is the 8-zone controller, the KiCad
variant "4-zone" leaves zones 5 to 8 (their triac channels and terminals) off.

Circuit in one paragraph. 24 VAC from a Class 2 transformer enters on J1.
Terminal 2 of J1 is the circuit ground (GND), so the logic is referenced to one
leg of the transformer. Terminal 1 goes through a 1.5 A PTC (F1) to VAC, which
is the valve common (COM) terminal. Each valve output is a sensitive-gate triac
(Z0103MN) between its zone terminal and TRTN; TRTN returns to GND through a
0.33 ohm shunt (R6) that the ESP32 reads on IO36 to detect a shorted valve
cable. The gates are driven straight from ESP32 GPIOs through 220 ohm with
positive gate current (quadrants I and IV). A half-wave rectifier (D2) and a
100 uF capacitor make VRAW (about 34 V at 24 VAC), and a 60 V buck regulator
(LMR16006X) makes 3.3 V for an ESP32-WROOM-32E, a plug-in 0.96 inch I2C OLED
module and three buttons. Sensor inputs: two capacitive soil probes (switched
3.3 V supply, ADC1), DS18B20, rain sensor contact, flow meter pulses.

Every LCSC number was looked up in the JLCPCB parts list of 2026-12-14
(see parts-sources.md). Coordinates are millimetres on the schematic page,
on the 1.27 mm grid; G is 2.54 mm.
"""

from pathlib import Path

from hwflow.design import DOWN, LEFT, RIGHT, UP, Design

BOARD = Path(__file__).resolve().parent.parent

G = 2.54

R0603 = "Resistor_SMD:R_0603_1608Metric"
R0805 = "Resistor_SMD:R_0805_2012Metric"
R2512 = "Resistor_SMD:R_2512_6332Metric"
C0603 = "Capacitor_SMD:C_0603_1608Metric"
C0805 = "Capacitor_SMD:C_0805_2012Metric"
C1206 = "Capacitor_SMD:C_1206_3216Metric"
C1210 = "Capacitor_SMD:C_1210_3225Metric"
SMA = "Diode_SMD:D_SMA"
SMB = "Diode_SMD:D_SMB"
SOD323 = "Diode_SMD:D_SOD-323"
KF301_2 = "TerminalBlock_Phoenix:TerminalBlock_Phoenix_MKDS-1,5-2_1x02_P5.00mm_Horizontal"
KF301_3 = "TerminalBlock_Phoenix:TerminalBlock_Phoenix_MKDS-1,5-3_1x03_P5.00mm_Horizontal"
KF350_2 = "TerminalBlock_Phoenix:TerminalBlock_Phoenix_PT-1,5-2-3.5-H_1x02_P3.50mm_Horizontal"
KF350_3 = "TerminalBlock_Phoenix:TerminalBlock_Phoenix_PT-1,5-3-3.5-H_1x03_P3.50mm_Horizontal"

# LCSC numbers (JLCPCB parts list, 2026-12-14). Value -> (lcsc, footprint).
R_ = {
    "10R": "C22859", "22R": "C23345", "100R": "C22775", "220R": "C22962", "330R": "C23138",
    "1k": "C21190", "4k7": "C23162", "10k": "C25804", "22k": "C31850", "33k": "C4216",
    "47k": "C25819", "100k": "C25803",
}
C_100N = "C14663"   # 100 nF 50 V X7R 0603
C_10N = "C57112"    # 10 nF 50 V X7R 0603
C_1U = "C15849"     # 1 uF 50 V X5R 0603
C_10U = "C15850"    # 10 uF 25 V X5R 0805
C_22U = "C12891"    # 22 uF 25 V X5R 1206
C_SD05 = "C502527"  # SD05 5 V TVS, SOD-323

ZONES = ["MV", "Z1", "Z2", "Z3", "Z4", "Z5", "Z6", "Z7", "Z8"]
# ESP32 GPIO of each output. None of them is a strapping pin, none drives a
# level during boot, and every one has the 1k gate resistor to MT1 that keeps
# the triac off while the pin floats.
ZONE_GPIO = {"MV": "IO4", "Z1": "IO16", "Z2": "IO17", "Z3": "IO18", "Z4": "IO19",
             "Z5": "IO23", "Z6": "IO25", "Z7": "IO26", "Z8": "IO27"}


def res(s, ref, value, at, a, b, rot=0, fp=R0603, lcsc=None):
    r = s.part(ref, "Device:R", at=at, rot=rot, value=value, footprint=fp, lcsc=lcsc or R_[value])
    s.connect(a, r[1])
    s.connect(b, r[2])
    return r


def cap(s, ref, value, lcsc, at, a, b, fp=C0603, rot=0):
    c = s.part(ref, "Device:C", at=at, rot=rot, value=value, footprint=fp, lcsc=lcsc)
    s.connect(a, c[1])
    s.connect(b, c[2])
    return c


def tvs5(s, ref, at, net, gnd):
    d = s.part(ref, "Device:D_Zener", at=at, rot=90, value="SD05", footprint=SOD323, lcsc=C_SD05)
    s.connect(net, d["K"])
    s.connect(gnd, d["A"])
    return d


# --------------------------------------------------------------------------- power
def power(s):
    gnd = s.power("GND", netclass="Power")
    v33 = s.power("+3V3", netclass="Power")
    ac_in = s.global_net("AC_IN", netclass="AC24")
    vac = s.global_net("VAC", netclass="AC24")
    trtn = s.global_net("TRTN", netclass="AC24")
    isense = s.global_net("ISENSE")
    rect = s.net("RECT_IN", netclass="Power")
    vraw = s.net("VRAW", netclass="Power")
    en = s.net("BUCK_EN")
    cb = s.net("BUCK_CB")
    sw = s.net("BUCK_SW", netclass="Power")
    fb = s.net("BUCK_FB")
    isr = s.net("ISENSE_RAW")

    s.frame(6 * G, 8 * G, 60 * G, 34 * G, "24 VAC input, valve common, half-wave rectifier")
    f1 = s.part("F1", "Device:Polyfuse", at=(14 * G, 16 * G), rot=90, value="1.5A 60V",
                footprint="Fuse:Fuse_2920_7451Metric", lcsc="C19078738")
    s.connect(ac_in, f1[1])
    s.connect(vac, f1[2])
    d1 = s.part("D1", "Device:D_TVS", at=(22 * G, 24 * G), rot=90, value="SMBJ48CA", footprint=SMB,
                lcsc="C84729")
    s.connect(vac, d1[1])
    s.connect(gnd, d1[2])
    res(s, "R1", "3R 1W", (30 * G, 16 * G), vac, rect, rot=90, fp=R2512, lcsc="C2936639")
    d2 = s.part("D2", "Device:D", at=(38 * G, 16 * G), rot=180, value="M7", footprint=SMA, lcsc="C95872")
    s.connect(rect, d2["A"])
    s.connect(vraw, d2["K"])
    c1 = s.part("C1", "Device:C_Polarized", at=(44 * G, 24 * G), value="100u 63V",
                footprint="Capacitor_SMD:CP_Elec_10x10.5", lcsc="C116430")
    s.connect(vraw, c1[1])
    s.connect(gnd, c1[2])
    d3 = s.part("D3", "Device:D_Zener", at=(50 * G, 24 * G), rot=90, value="SMBJ48A", footprint=SMB,
                lcsc="C123822")
    s.connect(vraw, d3["K"])
    s.connect(gnd, d3["A"])
    cap(s, "C2", "2u2 100V", "C55151", (56 * G, 24 * G), vraw, gnd, fp=C1210)
    s.text("VRAW: 34 V at 24 VAC, 43 V at 28 VAC + 10 %. D3 clamps surges below the 65 V limit of U1.",
           (8 * G, 32 * G))

    s.frame(6 * G, 38 * G, 60 * G, 72 * G, "3.3 V buck regulator (60 V input)")
    u1 = s.part("U1", "Regulator_Switching:LMR16006YQ", at=(28 * G, 52 * G), value="LMR16006XDDCR",
                footprint="Package_TO_SOT_SMD:SOT-23-6", lcsc="C87080")
    s.connect(vraw, u1["VIN"], stub=2 * G)
    s.connect(en, u1["~{SHDN}"], stub=2 * G)
    s.connect(gnd, u1["GND"])
    s.connect(cb, u1["CB"], stub=2 * G)
    s.connect(sw, u1["SW"], stub=2 * G)
    s.connect(fb, u1["FB"], stub=2 * G)
    res(s, "R2", "100k", (12 * G, 46 * G), vraw, en)
    res(s, "R3", "10k", (12 * G, 58 * G), en, gnd)
    cap(s, "C3", "100n", C_100N, (40 * G, 44 * G), cb, sw)
    d4 = s.part("D4", "Device:D_Schottky", at=(44 * G, 56 * G), rot=90, value="SS210", footprint=SMA,
                lcsc="C14996")
    s.connect(sw, d4["K"])
    s.connect(gnd, d4["A"])
    lx = s.part("L1", "Device:L", at=(50 * G, 48 * G), rot=90, value="22u",
                footprint="Inductor_SMD:L_Sunlord_SWPA5040S", lcsc="C68434")
    s.connect(sw, lx[1])
    s.connect(v33, lx[2])
    res(s, "R4", "33k", (34 * G, 64 * G), v33, fb)
    res(s, "R5", "10k", (40 * G, 64 * G), fb, gnd)
    cap(s, "C4", "22u", C_22U, (52 * G, 62 * G), v33, gnd, fp=C1206)
    cap(s, "C5", "22u", C_22U, (57 * G, 62 * G), v33, gnd, fp=C1206)
    s.text("Vout = 0.765 V x (1 + 33k / 10k) = 3.29 V. EN: on above about 17 V on VRAW.", (8 * G, 70 * G))

    s.frame(64 * G, 8 * G, 110 * G, 40 * G, "Valve current sense (shared return)")
    res(s, "R6", "0R33 1W", (72 * G, 20 * G), trtn, gnd, fp=R2512, lcsc="C2934378")
    res(s, "R7", "1k", (82 * G, 16 * G), trtn, isr, rot=90)
    res(s, "R8", "0R", (92 * G, 16 * G), isr, isense, rot=90, lcsc="C21189")
    d5 = s.part("D5", "Diode:BAT54S", at=(98 * G, 26 * G), value="BAT54S",
                footprint="Package_TO_SOT_SMD:SOT-23", lcsc="C7420333")
    s.connect(isr, d5[3], stub=2 * G)
    s.connect(gnd, d5[1], stub=2 * G)
    s.connect(v33, d5[2], stub=2 * G)
    cap(s, "C6", "10n", C_10N, (88 * G, 28 * G), isr, gnd)
    s.text("0.33 ohm: one valve (0.25 A rms) gives 0.12 V peak, a short on a\n"
           "40 VA transformer about 1.9 V peak. Firmware samples IO36 at 11 dB\n"
           "and switches all outputs off above its limit. BAT54S clamps the\n"
           "negative half cycle.", (66 * G, 36 * G))
    flg = s.part("#FLG1", "power:PWR_FLAG", at=(100 * G, 50 * G))
    s.connect(gnd, flg[1])
    flg2 = s.part("#FLG2", "power:PWR_FLAG", at=(106 * G, 50 * G))
    s.connect(ac_in, flg2[1])
    flg3 = s.part("#FLG3", "power:PWR_FLAG", at=(100 * G, 58 * G))
    s.connect(vraw, flg3[1])
    flg4 = s.part("#FLG4", "power:PWR_FLAG", at=(106 * G, 58 * G))
    s.connect(v33, flg4[1])


# --------------------------------------------------------------------------- mcu
def mcu(s):
    gnd = s.power("GND", netclass="Power")
    v33 = s.power("+3V3", netclass="Power")
    en, io0 = s.net("EN"), s.net("IO0")
    txd, rxd = s.net("TXD0"), s.net("RXD0")
    sda, scl = s.net("SDA"), s.net("SCL")
    nxt, prv = s.net("BTN_NEXT"), s.net("BTN_PREV")
    led = s.net("LED")
    ledk = s.net("LED_A")
    g = {n: s.global_net(n) for n in ("ISENSE", "RAIN", "FLOW", "TEMP_DQ", "SOIL1", "SOIL2", "SOIL_PWR_EN")}
    ctrl = {z: s.global_net(f"{z}_CTRL") for z in ZONES}

    u = s.part("U2", "RF_Module:ESP32-WROOM-32E", at=(60 * G, 40 * G), value="ESP32-WROOM-32E-N4",
               footprint="Evapo:ESP32-WROOM-32E", lcsc="C701341")
    s.connect(v33, u["VDD"])
    s.connect(gnd, u.pins("GND"))
    s.connect(en, u["EN"], stub=3 * G)
    s.connect(io0, u["IO0"], stub=3 * G)
    s.connect(txd, u["TXD0/IO1"], stub=3 * G)
    s.connect(rxd, u["RXD0/IO3"], stub=3 * G)
    s.connect(sda, u["IO21"], stub=3 * G)
    s.connect(scl, u["IO22"], stub=3 * G)
    s.connect(nxt, u["IO13"], stub=3 * G)
    s.connect(prv, u["IO14"], stub=3 * G)
    s.connect(led, u["IO2"], stub=3 * G)
    s.connect(g["ISENSE"], u["SENSOR_VP"], stub=3 * G)
    s.connect(g["RAIN"], u["SENSOR_VN"], stub=3 * G)
    s.connect(g["FLOW"], u["IO34"], stub=3 * G)
    s.connect(g["TEMP_DQ"], u["IO15"], stub=3 * G)
    s.connect(g["SOIL1"], u["IO32"], stub=3 * G)
    s.connect(g["SOIL2"], u["IO33"], stub=3 * G)
    s.connect(g["SOIL_PWR_EN"], u["IO5"], stub=3 * G)
    for z in ZONES:
        s.connect(ctrl[z], u[ZONE_GPIO[z]], stub=3 * G)
    s.nc_rest(u)  # IO12 (strapping: flash voltage, must stay low), IO35, NC pins

    s.frame(6 * G, 8 * G, 34 * G, 40 * G, "Supply decoupling, reset")
    cap(s, "C7", "10u", C_10U, (10 * G, 16 * G), v33, gnd, fp=C0805)
    cap(s, "C8", "100n", C_100N, (16 * G, 16 * G), v33, gnd)
    cap(s, "C9", "22u", C_22U, (22 * G, 16 * G), v33, gnd, fp=C1206)
    res(s, "R9", "10k", (12 * G, 30 * G), v33, en)
    cap(s, "C10", "1u", C_1U, (18 * G, 30 * G), en, gnd)

    s.frame(6 * G, 44 * G, 34 * G, 96 * G, "Buttons (active low), status LED")
    for i, (ref, net, label) in enumerate((("SW1", io0, "OK / BOOT"), ("SW2", nxt, "NEXT"),
                                           ("SW3", prv, "PREV"))):
        y = (52 + 12 * i) * G
        sw = s.part(ref, "Switch:SW_Push", at=(24 * G, y), rot=90, value=label,
                    footprint="Button_Switch_SMD:SW_SPST_PTS645Sx43SMTR92", lcsc="C7470161")
        s.connect(net, sw[2])
        s.connect(gnd, sw[1])
        res(s, f"R{10 + i}", "10k", (12 * G, y), v33, net)
    res(s, "R13", "1k", (12 * G, 90 * G), led, ledk)
    d6 = s.part("D6", "Device:LED", at=(22 * G, 90 * G), rot=270, value="RED",
                footprint="LED_SMD:LED_0603_1608Metric", lcsc="C2286")
    s.connect(ledk, d6["A"])
    s.connect(gnd, d6["K"])

    s.frame(96 * G, 8 * G, 128 * G, 40 * G, "OLED module socket (0.96 inch SSD1306, I2C)")
    res(s, "R14", "4k7", (100 * G, 16 * G), v33, sda)
    res(s, "R15", "4k7", (106 * G, 16 * G), v33, scl)
    cap(s, "C11", "100n", C_100N, (112 * G, 16 * G), v33, gnd)
    j = s.part("J12", "Connector_Generic:Conn_01x04", at=(122 * G, 30 * G), value="OLED GND VCC SCL SDA",
               footprint="Connector_PinSocket_2.54mm:PinSocket_1x04_P2.54mm_Vertical", lcsc="C2718488")
    s.connect(gnd, j[1])
    s.connect(v33, j[2])
    s.connect(scl, j[3])
    s.connect(sda, j[4])
    s.text("The module (128x64, SSD1306, pin order GND VCC SCL SDA)\nis bought separately and plugged in.",
           (98 * G, 38 * G))

    s.frame(96 * G, 46 * G, 128 * G, 80 * G, "Programming header (USB-UART adapter, 3.3 V)")
    h = s.part("J13", "Connector_Generic:Conn_01x06", at=(120 * G, 62 * G), value="GND 3V3 TX RX EN IO0",
               footprint="Connector_PinHeader_2.54mm:PinHeader_1x06_P2.54mm_Vertical", lcsc="C492405")
    s.connect(gnd, h[1])
    s.connect(v33, h[2])
    s.connect(txd, h[3])
    s.connect(rxd, h[4])
    s.connect(en, h[5])
    s.connect(io0, h[6])


# --------------------------------------------------------------------------- one valve output
def channel(s):
    ctrl = s.port("CTRL", "input")
    out = s.port("OUT", "passive", side="right", netclass="AC24")
    trtn = s.port("TRTN", "passive", side="right", netclass="AC24")
    gate = s.net("GATE")
    snub = s.net("SNUB", netclass="AC24")

    s.frame(8 * G, 10 * G, 76 * G, 46 * G, "Valve output: sensitive-gate triac, snubber, surge clamp")
    res(s, "R1", "220R", (20 * G, 24 * G), ctrl, gate, rot=90)
    res(s, "R2", "1k", (30 * G, 34 * G), gate, trtn)
    q = s.part("Q1", "Triac_Thyristor:Z0103MN", at=(40 * G, 24 * G), value="Z0103MN",
               footprint="Package_TO_SOT_SMD:SOT-223", lcsc="C256471")
    s.connect(gate, q["G"], stub=2 * G)
    s.connect(out, q.pins("A2"), stub=2 * G)
    s.connect(out, q["A4"], stub=2 * G)
    s.connect(trtn, q["A1"], stub=2 * G)
    res(s, "R3", "100R", (54 * G, 20 * G), out, snub, fp=R0805, lcsc="C17408")
    cap(s, "C1", "10n 100V", "C18741", (54 * G, 32 * G), snub, trtn, fp=C0805)
    d = s.part("D1", "Device:D_TVS", at=(64 * G, 26 * G), rot=90, value="SMAJ48CA", footprint=SMA,
               lcsc="C19077553")
    s.connect(out, d[1])
    s.connect(trtn, d[2])
    s.text("Gate current (3.3 V - 1.3 V) / 220R = 9 mA, minus 1.3 mA in R2:\n"
           "above the 5 mA IGT of quadrant IV. R2 holds the gate off while the GPIO floats.",
           (10 * G, 42 * G))


# --------------------------------------------------------------------------- sensors
def sensors(s):
    gnd = s.power("GND", netclass="Power")
    v33 = s.power("+3V3", netclass="Power")
    g = {n: s.global_net(n) for n in ("RAIN", "FLOW", "TEMP_DQ", "SOIL1", "SOIL2", "SOIL_PWR_EN")}
    v33f = s.net("3V3_SOILF")
    spg = s.net("SOIL_PG")
    svp = s.net("SOIL_V")
    s1t, s2t = s.net("SOIL1_T"), s.net("SOIL2_T")
    tv, tdq = s.net("TEMP_V"), s.net("TEMP_T")
    rt, ft = s.net("RAIN_T"), s.net("FLOW_T")

    s.frame(6 * G, 8 * G, 70 * G, 40 * G, "Switched soil probe supply (high = on)")
    f2 = s.part("F2", "Device:Polyfuse", at=(12 * G, 16 * G), rot=90, value="50mA 60V",
                footprint="Fuse:Fuse_1206_3216Metric", lcsc="C2830235")
    s.connect(v33, f2[1])
    s.connect(v33f, f2[2])
    q2 = s.part("Q2", "Transistor_FET:AO3401A", at=(30 * G, 18 * G), rot=270, value="AO3401A",
                lcsc="C15127")
    s.connect(v33f, q2["S"], stub=2 * G)
    s.connect(svp, q2["D"], stub=2 * G)
    s.connect(spg, q2["G"], stub=2 * G)
    res(s, "R16", "100k", (22 * G, 28 * G), v33f, spg)
    q3 = s.part("Q3", "Transistor_FET:AO3400A", at=(40 * G, 32 * G), value="AO3400A", lcsc="C20917")
    s.connect(spg, q3["D"], stub=2 * G)
    s.connect(gnd, q3["S"], stub=2 * G)
    s.connect(g["SOIL_PWR_EN"], q3["G"], stub=2 * G)
    res(s, "R17", "100k", (48 * G, 32 * G), g["SOIL_PWR_EN"], gnd)
    tvs5(s, "D7", (58 * G, 20 * G), svp, gnd)

    s.frame(6 * G, 44 * G, 70 * G, 96 * G, "Soil probe inputs (ADC1, divider 0.68, open wire reads 0 V)")
    for i, (sig, term, refs) in enumerate(((g["SOIL1"], s1t, (18, 19, 12, 8, 7)),
                                           (g["SOIL2"], s2t, (20, 21, 13, 9, 8)))):
        y = (52 + 22 * i) * G
        ra, rb, cc, dd, jj = refs
        tvs5(s, f"D{dd}", (12 * G, y + 4 * G), term, gnd)
        res(s, f"R{ra}", "22k", (22 * G, y), term, sig, rot=90)
        res(s, f"R{rb}", "47k", (32 * G, y + 6 * G), sig, gnd)
        cap(s, f"C{cc}", "100n", C_100N, (38 * G, y + 6 * G), sig, gnd)
        j = s.part(f"J{jj}", "Connector:Screw_Terminal_01x03", at=(58 * G, y + 4 * G),
                   value=f"SOIL{i + 1} V+ SIG GND", footprint=KF350_3, lcsc="C474893")
        s.connect(svp, j[1])
        s.connect(term, j[2])
        s.connect(gnd, j[3])

    s.frame(76 * G, 8 * G, 130 * G, 40 * G, "DS18B20 temperature (1-Wire)")
    f3 = s.part("F3", "Device:Polyfuse", at=(82 * G, 16 * G), rot=90, value="50mA 60V",
                footprint="Fuse:Fuse_1206_3216Metric", lcsc="C2830235")
    s.connect(v33, f3[1])
    s.connect(tv, f3[2])
    res(s, "R22", "4k7", (92 * G, 24 * G), v33, g["TEMP_DQ"])
    res(s, "R23", "100R", (100 * G, 20 * G), g["TEMP_DQ"], tdq, rot=90)
    tvs5(s, "D10", (108 * G, 28 * G), tdq, gnd)
    j9 = s.part("J9", "Connector:Screw_Terminal_01x03", at=(124 * G, 24 * G), value="TEMP V+ DQ GND",
                footprint=KF350_3, lcsc="C474893")
    s.connect(tv, j9[1])
    s.connect(tdq, j9[2])
    s.connect(gnd, j9[3])

    s.frame(76 * G, 44 * G, 130 * G, 96 * G, "Rain sensor and flow meter (contact to GND)")
    for i, (sig, term, refs, name) in enumerate(((g["RAIN"], rt, (24, 25, 14, 11, 10), "RAIN"),
                                                 (g["FLOW"], ft, (26, 27, 15, 12, 11), "FLOW"))):
        y = (54 + 22 * i) * G
        ra, rb, cc, dd, jj = refs
        tvs5(s, f"D{dd}", (84 * G, y + 4 * G), term, gnd)
        res(s, f"R{ra}", "1k", (94 * G, y), term, sig, rot=90)
        res(s, f"R{rb}", "10k", (102 * G, y - 6 * G), v33, sig)
        cap(s, f"C{cc}", "10n", C_10N, (108 * G, y + 6 * G), sig, gnd)
        j = s.part(f"J{jj}", "Connector:Screw_Terminal_01x02", at=(124 * G, y + 2 * G),
                   value=f"{name} SIG GND", footprint=KF350_2, lcsc="C474892")
        s.connect(term, j[1])
        s.connect(gnd, j[2])


# --------------------------------------------------------------------------- root
def build() -> Design:
    d = Design("evapo-a", "Evapo controller rev A (cost-down, ESP32-WROOM-32E, 8 / 4 zones)",
               rev="A", date="2026-12-14", company="Evapo",
               footprint_dirs=(str(BOARD / "lib"),))
    d.netclass_priority = ["AC24", "Power", "Default"]
    pw = d.sheet("power", "24 VAC input, 3.3 V supply, valve current sense", build=power)
    mc = d.sheet("mcu", "ESP32-WROOM-32E, OLED, buttons, programming", build=mcu)
    ch = d.sheet("channel", "Valve output (triac)", build=channel)
    se = d.sheet("sensors", "Sensor inputs", build=sensors)

    r = d.root
    gnd = r.power("GND", netclass="Power")
    ac_in = r.global_net("AC_IN", netclass="AC24")
    vac = r.global_net("VAC", netclass="AC24")
    trtn = r.global_net("TRTN", netclass="AC24")
    outs = {z: r.net(f"OUT_{z}", netclass="AC24") for z in ZONES}

    r.instantiate(pw, "POWER", at=(10 * G, 12 * G), connect={}, width=16 * G)
    r.instantiate(mc, "MCU", at=(10 * G, 20 * G), connect={}, width=16 * G)
    r.instantiate(se, "SENSORS", at=(10 * G, 28 * G), connect={}, width=16 * G)
    for i, z in enumerate(ZONES):
        x, y = (34 + 26 * (i % 3)) * G, (12 + 8 * (i // 3)) * G
        r.instantiate(ch, z, at=(x, y), width=12 * G, ref_offset=100 * (i + 1),
                      connect={"CTRL": r.global_net(f"{z}_CTRL"), "OUT": outs[z], "TRTN": trtn})

    r.frame(10 * G, 40 * G, 112 * G, 62 * G, "Field terminals, 5.0 mm pitch (24 VAC side)")
    j1 = r.part("J1", "Connector:Screw_Terminal_01x02", at=(16 * G, 50 * G), value="24VAC 24VAC",
                footprint=KF301_2, lcsc="C474881")
    r.connect(ac_in, j1[1])
    r.connect(gnd, j1[2])
    j2 = r.part("J2", "Connector:Screw_Terminal_01x03", at=(30 * G, 50 * G), value="COM COM MV",
                footprint=KF301_3, lcsc="C474882")
    r.connect(vac, j2[1], j2[2])
    r.connect(outs["MV"], j2[3])
    for k in range(4):
        jz = r.part(f"J{3 + k}", "Connector:Screw_Terminal_01x02", at=((46 + 16 * k) * G, 50 * G),
                    value=f"Z{2 * k + 1} Z{2 * k + 2}", footprint=KF301_2, lcsc="C474881")
        r.connect(outs[f"Z{2 * k + 1}"], jz[1])
        r.connect(outs[f"Z{2 * k + 2}"], jz[2])

    r.frame(10 * G, 66 * G, 60 * G, 80 * G, "Mechanical")
    for i in range(4):
        r.part(f"H{i + 1}", "Mechanical:MountingHole", at=((16 + 10 * i) * G, 74 * G), value="M3",
               footprint="MountingHole:MountingHole_3.2mm_M3", in_bom=False)
    for i in range(3):
        r.part(f"H{i + 5}", "Mechanical:MountingHole", at=((16 + 10 * i) * G, 78 * G), value="M2",
               footprint="MountingHole:MountingHole_2.2mm_M2", in_bom=False)
    r.text("H5-H7: M2 standoffs (11 mm, nylon) for the 0.96 inch OLED module, 23.5 x 23.8 mm hole pattern.\nThe fourth corner is in the antenna keep-out of U2 and has no hole.",
           (10 * G, 82 * G))
    r.text("Valve wiring: each valve between COM and its zone terminal. MV = master valve or pump-start relay.\n"
           "J1 terminal 2 is the circuit ground: the 24 VAC transformer secondary must not be earthed.",
           (10 * G, 36 * G))

    dnp4 = []
    for z in ("Z5", "Z6", "Z7", "Z8"):
        o = 100 * (ZONES.index(z) + 1)
        dnp4 += [f"R{o + 1}", f"R{o + 2}", f"R{o + 3}", f"C{o + 1}", f"Q{o + 1}", f"D{o + 1}"]
    dnp4 += ["J5", "J6"]
    d.variant("4-zone", dnp4, "4 zones + master valve: zones 5 to 8 and their terminals not fitted")
    return d
