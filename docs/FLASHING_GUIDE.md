# Flashing Guide — Stock TP-Link XC220-G3v v2 to U-Boot `2026.07` & OpenWrt

> [!CAUTION]
> **Flashing a bootloader can brick your router.** Do NOT skip Step 2 (full 16 MiB SPI NOR backup + checksum verification). Never erase or overwrite `misc` (`0xf40000..0x1000000`).

## 1. Requirements

- **TP-Link XC220-G3v v2** (EcoNet `EN7528HU`, `256 MiB` DDR3, `16 MiB` `XM25QH128C` SPI NOR)
- **3.3V USB-to-TTL UART adapter** (`TX`, `RX`, `GND` — **do NOT connect `VCC`**, never use 5V!)
- **Ethernet cable** connected to a LAN port (`192.168.1.10/24` on your PC running a TFTP server)
- Serial terminal with XMODEM-CRC / YMODEM support (e.g., `picocom` + `lrzsz` `sx`/`sb`, or `minicom`)
- Optional safety net: **CH341A SPI programmer + SOIC-8 clip** (3.3V modded)
- Built images from [`tplink-xc220-g3v-v2-openwrt`](https://github.com/SanjayRavindran/tplink-xc220-g3v-v2-openwrt):
  - `openwrt-airoha-en7528-tplink_xc220-g3v-tcboot.bin` (`1,048,576` B — Stage-1 + U-Boot `2026.07`)
  - `openwrt-airoha-en7528-tplink_xc220-g3v-initramfs-kernel.bin`
  - `openwrt-airoha-en7528-tplink_xc220-g3v-squashfs-sysupgrade.bin`

## 2. Connect UART & Interrupt Stock `free bootbase` v1.1

Stock XC220-G3v v2 runs **EcoNet `free bootbase` v1.1** (not U-Boot). Connect UART at **`115200 8N1`**, flow control off, and power on:

1. **Stage 1 (`7528DRAMC V1.8`):**
   ```text
   Press 'x' or 'b' key in 1 secs to enter or skip bootloader upgrade.
   ```
   Press `b` to enter Stage 2 (or `x` later when flashing `tcboot.bin`).
2. **Stage 2 (`free bootbase` v1.1):**
   ```text
   Press any key in 1 secs to enter boot command mode.
   ```
   Press any key to drop into the **`bldr> `** prompt.

## 3. Mandatory Full 16 MiB SPI NOR Backup

Ignore the inaccurate fallback output of `bldr> mtd`. Use the real TP-Link `tc3162` 16 MiB layout:

| Partition | Flash Offset | MMIO (`bldr>`) | Size | Contents |
|---|---|---|---|---|
| `boot` | `0x000000..0x040000` | `0xbc000000` | `256 KiB` | Stock `7528DRAMC` + `free bootbase` + MRD |
| `romfile` | `0x040000..0x050000` | `0xbc040000` | `64 KiB` | Stock config area |
| `kernel` | `0x050000..0x270000` | `0xbc050000` | `2,176 KiB` | Stock kernel |
| `rootfs` | `0x270000..0xf40000` | `0xbc270000` | `13,120 KiB` | Stock SquashFS |
| `misc` | `0xf40000..0x1000000` | `0xbcf40000` | `768 KiB` | **Unique MAC, Wi-Fi EEPROMs & EN7571 BoB — BACK UP TWICE** |

You can dump via:
- **External CH341A programmer** (`flashrom -p ch341a_spi -r backup1.bin` and `backup2.bin`, verify `sha256sum` matches), **OR**
- **UART `bldr> dump <addr> <len>`** (`dump bcf40000 c0000` for `misc`, `dump bc000000 40000` for `boot`, etc. — slower at `115200` baud, do 2 passes and verify identical SHA-256).

**Verify critical offsets inside `misc` (`backup.bin[0xf40000:0x1000000]`):**
- `+0x0f100`: Factory MAC address (6 bytes, matches sticker)
- `+0x10000`: EN7571 BoB optical calibration (`01 07 05 07` LE magic -> `0x07050701`)
- `+0x60000`: MT7592 / MT7603E 2.4 GHz Wi-Fi EEPROM (`92 75` magic)
- `+0x70000`: MT7663 / MT7613E 5 GHz Wi-Fi EEPROM (`63 76` magic)

## 4. Flash U-Boot `2026.07` (`tcboot.bin`)

**Method A — Recommended via `bldr>` RAM upload + `flash`:**
1. Note the exact `tcboot.bin` byte size (`1048576` = `0x100000`). **Only flash the first `0xf0000` bytes** (`983040` B) so `u-boot-env` (`0xf0000..0x100000`) stays clean (you may flash `0xf0000` from the `1 MiB` image after verifying the header):
   - Bytes `0x00000c..0x00000f` must be `36 35 37 38` (`"6578"`).
   - Bytes `0x020000..0x020003` must be `45 43 4e 54` (`"ECNT"`).
2. At `bldr>`, transfer `tcboot.bin` into free RAM at `0x81000000`:
   ```text
   bldr> xmdm 0x81000000 983040
   ```
   Send the first `983040` bytes (`head -c 983040 tcboot.bin > tcboot_960k.bin`) using XMODEM-CRC (`sx -k tcboot_960k.bin < /dev/ttyUSB0 > /dev/ttyUSB0`).
3. Verify the magic words in RAM:
   ```text
   bldr> memrl 8100000c
   bldr> memrl 81020000
   ```
   Confirm `38373536` and `544E4345`.
4. Write to SPI NOR (`oob=0` for SPI NOR!):
   ```text
   bldr> flash 0 81000000 f0000 0
   ```
5. Reset (`bldr> re`). You should see U-Boot `2026.07` banner and bootmenu on UART!

**Method B — Stage-1 `'x'` XMODEM-CRC bootloader upgrade:**
- Reboot and press `x` at `Press 'x' or 'b' key in 1 secs to enter or skip bootloader upgrade.` (streams `'C'`). Send `tcboot_960k.bin` via XMODEM-CRC.

## 5. Install OpenWrt via U-Boot `2026.07`

1. Put your PC Ethernet on **`192.168.1.10/24`** serving `openwrt-airoha-en7528-tplink_xc220-g3v-squashfs-sysupgrade.bin` over TFTP.
2. Interrupt U-Boot during the 3-second bootdelay and select:
   - **`3. Install OpenWrt sysupgrade via TFTP.`** (or run `run install_openwrt`), **OR**
   - **`1. Boot system via TFTP.`** to test `initramfs` in RAM first without erasing `firmware`.
   - No TFTP? Use **`4. Install OpenWrt sysupgrade via YMODEM (serial).`**
3. On first boot, U-Boot reads `misc+0xf100` for your factory MAC, erases/initializes JFFS2 overlay on `firmware`, and starts OpenWrt at `192.168.1.1` (LuCI + SSH).

## 6. Built-In Protections & Recovery

- **Reset Button Recovery:** Hold Reset while powering on to enter the U-Boot recovery `bootmenu` immediately.
- **Automatic Boot-Loop Guard (`bootlimit=3`):** If OpenWrt fails to reach `S99bootcount` 3 times in a row, U-Boot runs `altbootcmd` and drops into the recovery `bootmenu`. Select option `7` to reset `bootcount` after fixing.
- **Read-Only `misc`:** `mtd erase misc` is blocked in both U-Boot (`cmd/mtd.c`) and Linux DTS (`read-only`).
- **Upgrading U-Boot later:** Use `run upgrade_uboot` (validates exact `0x100000` size + `6578` + `ECNT` magic and writes only `0xf0000` bytes so `u-boot-env` is preserved).
- **Hard-Brick Recovery:** Restore your verified `backup.bin` with a 3.3V CH341A SPI programmer + SOIC-8 clip (`flashrom -p ch341a_spi -w backup.bin`).

## 7. Post-Flash Verification & Multi-ISP Setup

After OpenWrt boots at `192.168.1.1`:

```sh
# 1. Verify hardware telemetry (CPU boost, DRAMC 900 MT/s, EIP-93 3-mode bench, IRQ affinity)
xc220ctl --json hw
/usr/sbin/xc220-hw-helper crypto-bench --bytes 1048576

# 2. Verify boot protection & read-only partitions
fw_printenv bootcount bootlimit
cat /proc/mtd

# 3. Verify 4-VPE packet steering & HW flow offload
uci get network.globals.packet_steering   # 2
cat /sys/class/net/eth0/queues/rx-0/rps_cpus  # f
nft list flowtables

# 4. List & apply ISP profiles (or use LuCI -> xPON -> ISP Profiles)
xc220ctl isp list
```

To configure your ISP, open **LuCI → xPON → ISP Profiles**, edit a profile (enter your own PPPoE/SIP credentials, GPON serial or EPON MAC/LOID, and VLANs), and click **Apply**. Keep `xpon.main.enabled='0'` until fiber is connected.
