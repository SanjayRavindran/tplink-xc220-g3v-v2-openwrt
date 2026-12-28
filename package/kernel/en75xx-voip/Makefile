#
# EN75xx voice stack (PCM/TDM + Si3219x ProSLIC FXS driver) for OpenWrt.
# Upstream base credited to Sirherobrine23 (airoha_voip, GPL-2.0-only);
# trimmed to XC220-G3v v2 (Si32192 + OSLEC) hardware.
#
include $(TOPDIR)/rules.mk

PKG_NAME:=en75xx-voip
PKG_RELEASE:=5
PKG_LICENSE:=GPL-2.0-only
PKG_MAINTAINER:=Sanjay Ravindran <mail2snjyrvndrn@gmail.com>

include $(INCLUDE_DIR)/kernel.mk
include $(INCLUDE_DIR)/package.mk

EN75XX_VOIP_SOURCE_DIR:=$(if $(wildcard $(CURDIR)/src/Makefile),$(CURDIR),$(realpath $(CURDIR)/../../../..))

include ./firmware.mk

define KernelPackage/en75xx-lec
  SUBMENU:=Voice over IP
  TITLE:=OSLEC line echo canceller
  DEPENDS:=@TARGET_econet||TARGET_airoha
  FILES:=$(PKG_BUILD_DIR)/en75xx-lec.ko
  AUTOLOAD:=$(call AutoLoad,49,en75xx-lec)
endef

define KernelPackage/en75xx-pcm
  SUBMENU:=Voice over IP
  TITLE:=EcoNet/Airoha EN75xx PCM/TDM controller
  DEPENDS:=@TARGET_econet||TARGET_airoha +kmod-en75xx-lec
  FILES:= \
	$(PKG_BUILD_DIR)/en75xx-pcm.ko \
	$(PKG_BUILD_DIR)/en75xx-voice.ko
  AUTOLOAD:=$(call AutoLoad,50,en75xx-pcm en75xx-voice)
endef

define KernelPackage/en75xx-pcm/description
 TDM engine behind the FXS ports on EN751221, EN7528 and EN7523, plus
 the /dev/en75xx-fxsN character device that carries 8 kHz 16-bit linear
 audio to userspace.
endef

define KernelPackage/en75xx-slic-serial
  SUBMENU:=Voice over IP
  TITLE:=EcoNet/Airoha EN75xx ISI/CSI/ZSI SLIC transports
  DEPENDS:=+kmod-en75xx-pcm
  FILES:= \
	$(PKG_BUILD_DIR)/en75xx-isi-spi.ko \
	$(PKG_BUILD_DIR)/en75xx-zsi.ko
  AUTOLOAD:=$(call AutoLoad,51,en75xx-isi-spi en75xx-zsi)
endef

define KernelPackage/en75xx-slic-serial/description
 Shared serial transport for SLIC control protocols multiplexed over the
 EN75xx PCM wrapper (Skyworks ISI / ZSI framing).
endef

define KernelPackage/en75xx-slic-si3219x
  SUBMENU:=Voice over IP
  TITLE:=Skyworks Si3218x/Si3219x ProSLIC FXS (SPI/ISI)
  DEPENDS:=+kmod-en75xx-pcm +kmod-en75xx-slic-serial
  FILES:=$(PKG_BUILD_DIR)/en75xx-slic-si3219x.ko
  AUTOLOAD:=$(call AutoLoad,52,en75xx-slic-si3219x)
endef

define KernelPackage/en75xx-slic-si3219x/description
 ProSLIC FXS driver built on the Skyworks ProSLIC API with the EN75xx
 ISI transport (en75xx-isi-spi). Covers the Si32192 on TP-Link XC220-G3v.
endef

define Build/Prepare
	test -f $(EN75XX_VOIP_SOURCE_DIR)/src/Makefile || \
		{ echo "EN75xx VoIP source tree not found: $(EN75XX_VOIP_SOURCE_DIR)" >&2; exit 1; }
	mkdir -p $(PKG_BUILD_DIR) $(PKG_BUILD_DIR)/../include $(PKG_BUILD_DIR)/../vendor
	$(CP) $(EN75XX_VOIP_SOURCE_DIR)/src/. $(PKG_BUILD_DIR)/
	$(CP) $(EN75XX_VOIP_SOURCE_DIR)/include/. $(PKG_BUILD_DIR)/../include/
	$(CP) $(EN75XX_VOIP_SOURCE_DIR)/vendor/. $(PKG_BUILD_DIR)/../vendor/
endef

define Build/Compile
	+$(KERNEL_MAKE) M=$(PKG_BUILD_DIR) modules
endef

$(eval $(call KernelPackage,en75xx-lec))
$(eval $(call KernelPackage,en75xx-pcm))
$(eval $(call KernelPackage,en75xx-slic-serial))
$(eval $(call KernelPackage,en75xx-slic-si3219x))
$(eval $(call BuildPackage,en75xx-proslic-firmware))
