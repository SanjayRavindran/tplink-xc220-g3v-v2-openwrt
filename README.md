# OpenWrt (Main Snapshot + Airoha) for TP-Link XC220-G3v v2 (EcoNet EN7528)

> [!IMPORTANT]
> **Coming from stock TP-Link firmware? Read [`docs/FLASHING_GUIDE.md`](docs/FLASHING_GUIDE.md) first.** A verified full **16 MiB SPI NOR backup** (especially `misc` at `0xf40000..0x1000000`) is mandatory before flashing U-Boot or OpenWrt.

Complete **OpenWrt `main` snapshot (Linux `6.18`)** build for the **TP-Link XC220-G3v v2** (EcoNet `EN7528HU`, MIPS `1004Kc` 4-VPE, `256 MiB` DDR3, `16 MiB` `XM25QH128C` SPI NOR), rebased onto:
- **`openwrt/openwrt` `main`** (`30e256f721`)
- **`Sirherobrine23/openwrt` `airoha`** (`48356319ea`, all 92 commits rebased verbatim preserving every author)
- **Zero external `sirherobrine23.com.br` build-time dependency:** uses only official mainline OpenWrt feeds and `openwrt/mt76` (`8ff5a5a13a`). `airoha-dramc` (`Sirherobrine23/mips_dramc@42060f85`) and `en75xx-voip` (`Sirherobrine23/airoha_voip@01cb43c`) are vendored in-tree under GPL-2.0-only with full upstream attribution, and ARM-only `arm-trusted-firmware-tools/host` is skipped on MIPS subtargets.
- Companion repos:
  - **U-Boot `2026.07`:** [`tplink-xc220-g3v-v2-uboot`](https://github.com/SanjayRavindran/tplink-xc220-g3v-v2-uboot)
  - **Linux `6.18` kernel:** [`tplink-xc220-g3v-v2-kernel`](https://github.com/SanjayRavindran/tplink-xc220-g3v-v2-kernel)

---

## Disclaimers (Read Before Building or Flashing)

1. **No Warranty:** This firmware and tooling are provided **"AS IS"**, without warranty of any kind (express or implied), including merchantability or fitness for a particular purpose. Flashing third-party firmware and bootloaders carries risk of bricking your hardware.
2. **Mandatory Backup:** Your device's `misc` partition (`0xf40000..0x1000000`) contains unique per-unit factory data (MAC, EN7571 BoB laser calibration, MT7592 2.4 GHz & MT7663 5 GHz Wi-Fi EEPROMs). **It cannot be recreated if erased.** Always take and verify a full 16 MiB backup first.
3. **Laser & Optical Network Safety:** The EN7571/BOSA transceiver drives a Class-1 laser. Leave `xpon.main.enabled='0'` while fiber is disconnected, and never connect an uncalibrated or misconfigured GPON/EPON ONT to a live carrier OLT.
4. **ISP & Regulatory Compliance:** Using custom ONT firmware or configuring GPON/EPON serial/MAC/LOID spoofing may violate ISP terms of service or local telecommunications regulations. You are solely responsible for compliance.
5. **No Secrets Included:** Default ISP profiles in `/etc/config/xc220_isp` contain **no passwords, subscriber numbers, or personal serials**.
6. **Trademarks:** TP-Link, EcoNet, Airoha, MediaTek, Silicon Labs, Airtel, Jio, BSNL, OpenWrt, Linux, and Das U-Boot are trademarks of their respective owners.

---

## AI / LLM-Assisted Development Disclosure

Significant portions of the TP-Link XC220-G3v v2 device integration, `xc220-tools` C/ucode/LuCI utilities, FXS1 Si32192 SIP daemon, Multi-ISP profile manager, hardware bring-up fixes (GDMA, EIP-93, DRAMC, MT7663 EEPROM, 4-VPE packet steering), upstream rebasing, and documentation were developed with assistance from **Large Language Models (LLMs) / AI coding agents**:

- **Tooling & Agent:** **Google Antigravity (Gemini models)** working alongside the human repository maintainer.
- **Verification Standard:** All changes were cross-compiled cleanly for `mipsel_24kc` (`musl`) and live-tested on physical TP-Link XC220-G3v v2 hardware (including `9,600/9,600` 8-channel GDMA `dmatest.ko`, 3-mode EIP-93 hardware crypto verification, DRAMC `900 MT/s` telemetry, `40 MHz` SPI NOR, `1.0 GHz` CPU boost, `packet_steering=2`, PPE HW offload, Wi-Fi, EN7571 BoB, Si32192 ProSLIC init, and `bootlimit=3` U-Boot recovery). Always audit flash-writing and optical commands before using them on your hardware.

---

## Upstream Attribution

All upstream commit histories and authors are preserved verbatim:
- **OpenWrt Project** contributors (`openwrt/openwrt` `main`)
- **Matheus Sampaio Queiroga (`Sirherobrine23`)** — [`openwrt` (`airoha`)](https://github.com/Sirherobrine23/openwrt), [`airoha_kernel`](https://github.com/Sirherobrine23/airoha_kernel), [`en7523_u-boot`](https://github.com/Sirherobrine23/en7523_u-boot)
- **Cristian Papa**, **Ifran Ali**, **Razman Zaidi**, **Gilson Olegario**, **idiazraz**, **Caleb James DeLisle**, and every contributor recorded in `git log`

---

## Key Features (TP-Link XC220-G3v v2)

- **Hardened U-Boot `2026.07`:** Read-only `misc`, persistent `64 KiB` `u-boot-env`, `bootlimit=3` + `altbootcmd` recovery menu, Reset-button recovery, `bin2mac` factory MAC, and TFTP/YMODEM size & magic validation.
- **Full EN7528 SoC Acceleration:**
  - `1.0 GHz` CPU boost enabled by default (`ondemand`)
  - `25 MHz` SPI NOR flash clock (EN7528 CHIP-SCU `SPI_DIV` `0x11c` fixed; `40 MHz` DTS max cap)
  - **GDMA 8-channel memcpy** verified `9,600/9,600` (`0` failures) via `dmatest.ko`
  - **EIP-93 crypto engine** (`cbc(aes)`, `sha256`, `authenc(hmac(sha256),cbc(aes))`) with built-in CBC/DES fallbacks & 3-mode verification benchmark
  - **DDR3 DRAMC telemetry** (`900 MT/s`, `450 MHz`, `256 MiB`, `1` channel)
  - **PPE HW flow offload** + **4-VPE SMP packet steering (`mode 2`, `rps_cpus=f`)** + per-VPE IRQ affinity
- **Dual-Band Wi-Fi:** `MT7592/MT7603E` (2.4 GHz) and `MT7663/MT7613E` (5 GHz) with corrected `MT7663_EEPROM_SIZE` (`0x600`) NVMEM loading.
- **xPON & Multi-ISP One-Click Profile Manager (`xc220-tools` + LuCI):**
  - GPON/EPON runtime switching and MAC/SN/OMCI/CTC spoofing via `xpon-agent` + `xc220ctl`
  - Manage, edit, clone, and one-click apply ISP profiles (`Airtel GPON`, `JioFiber GPON`, `BSNL EPON/GPON`, custom EPON) configuring xPON, WAN VLAN/PPPoE/DHCP/MTU/IPv6, firewall, and VoIP together
  - `xc220-bob` EN7571 live BoB calibration & diagnostics tool
- **FXS1 Voice (`Si32192` ProSLIC):** `xc220-sipd` (with IMS outbound proxy, `auth_user`, `Route` header, and `reg_expires` support), `xc220-fxs`, DTMF codec, and LuCI VoIP UI.

---

## Building from Source

```bash
git clone https://github.com/SanjayRavindran/tplink-xc220-g3v-v2-kernel.git
git clone https://github.com/SanjayRavindran/tplink-xc220-g3v-v2-openwrt.git
cd tplink-xc220-g3v-v2-openwrt

./scripts/feeds update -a
./scripts/feeds install -a

cp configs/tplink_xc220-g3v.defconfig .config
# Update CONFIG_EXTERNAL_KERNEL_TREE if your kernel clone is elsewhere
sed -i "s|../tplink-xc220-g3v-v2-kernel|$(realpath ../tplink-xc220-g3v-v2-kernel)|" .config
make defconfig
make -j$(nproc)
```

Output images appear under `bin/targets/airoha/en7528/`:
- `openwrt-airoha-en7528-tplink_xc220-g3v-tcboot.bin` (`1 MiB`, flash first `0xf0000` bytes!)
- `openwrt-airoha-en7528-tplink_xc220-g3v-initramfs-kernel.bin`
- `openwrt-airoha-en7528-tplink_xc220-g3v-squashfs-sysupgrade.bin`
