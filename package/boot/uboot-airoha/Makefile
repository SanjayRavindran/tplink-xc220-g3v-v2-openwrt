include $(TOPDIR)/rules.mk
include $(INCLUDE_DIR)/kernel.mk

PKG_NAME:=uboot-airoha
PKG_VERSION:=2026.07
PKG_RELEASE:=1
PKG_SOURCE_PROTO:=git
PKG_SOURCE_URL:=https://github.com/SanjayRavindran/tplink-xc220-g3v-v2-uboot.git
PKG_SOURCE_VERSION:=cd89723a7b64b7d424dbb6913d1b867f92909e82
PKG_MIRROR_HASH:=skip

UBOOT_USE_INTREE_DTC:=1

include $(INCLUDE_DIR)/u-boot.mk
include $(INCLUDE_DIR)/package.mk

define U-Boot/Default
  BUILD_TARGET:=airoha
  LZMA_COMPRESS:=1
  HIDDEN:=1
endef

define U-Boot/en7528_reference
  NAME:=EN7528 Reference
  UBOOT_CONFIG:=en7528_generic
  BUILD_SUBTARGET:=en7528
  BUILD_DEVICES:=en7528_generic
endef
UBOOT_TARGETS += en7528_reference

define U-Boot/en7528_tplink_xc220-g3v
  NAME:=TP-Link XC220-G3v v2 (hardened)
  UBOOT_CONFIG:=en7528_tplink_xc220_g3v
  BUILD_SUBTARGET:=en7528
  BUILD_DEVICES:=tplink_xc220-g3v
  DEPENDS:=+TARGET_airoha_en7528:airoha-dramc
endef
UBOOT_TARGETS += en7528_tplink_xc220-g3v

define U-Boot/en7528_dasan_h660gm-a-airtel
  NAME:=DASAN H660GM-A (Airtel)
  UBOOT_CONFIG:=en7528_dasan_h660gm-a-airtel
  BUILD_SUBTARGET:=en7528
  BUILD_DEVICES:=dasan_h660gm-a-airtel
  DEPENDS:=+TARGET_airoha_en7528:airoha-dramc
endef
UBOOT_TARGETS += en7528_dasan_h660gm-a-airtel

define U-Boot/en7528_dasan_h660gm-a-generic
  NAME:=DASAN H660GM-A (Generic)
  UBOOT_CONFIG:=en7528_dasan_h660gm-a-generic
  BUILD_SUBTARGET:=en7528
  BUILD_DEVICES:=dasan_h660gm-a-generic
  DEPENDS:=+TARGET_airoha_en7528:airoha-dramc
endef
UBOOT_TARGETS += en7528_dasan_h660gm-a-generic

define U-Boot/en7528_jiofiber_jcow414
  NAME:=JioFiber JCOW414
  UBOOT_CONFIG:=en7528_jiofiber_jcow414
  BUILD_SUBTARGET:=en7528
  BUILD_DEVICES:=jiofiber_jcow414
  DEPENDS:=+TARGET_airoha_en7528:airoha-dramc
endef
UBOOT_TARGETS += en7528_jiofiber_jcow414

define U-Boot/en7528_jiofiber_jcow407
  NAME:=JioFiber JCOW407
  UBOOT_CONFIG:=en7528_jiofiber_jcow407
  BUILD_SUBTARGET:=en7528
  BUILD_DEVICES:=jiofiber_jcow407
  DEPENDS:=+TARGET_airoha_en7528:airoha-dramc
endef
UBOOT_TARGETS += en7528_jiofiber_jcow407

UBOOT_CUSTOMIZE_CONFIG := \
	--disable TOOLS_KWBIMAGE \
	--disable TOOLS_LIBCRYPTO \
	--disable TOOLS_MKEFICAPSULE \
	--enable DM_RNG \
	--enable RNG_AIROHA \
	--enable SERIAL_RX_BUFFER \
	--set-val SERIAL_RX_BUFFER_SIZE 256

define Build/Configure
	$(call Build/Configure/U-Boot)
	sed -i 's/CONFIG_TOOLS_LIBCRYPTO=y/# CONFIG_TOOLS_LIBCRYPTO is not set/' $(PKG_BUILD_DIR)/.config
endef

define Build/Compile
	$(call Build/Compile/U-Boot)
	$(if $(LZMA_COMPRESS), $(STAGING_DIR_HOST)/bin/lzma e \
		$(PKG_BUILD_DIR)/u-boot.bin \
		$(PKG_BUILD_DIR)/u-boot.lzma)
endef

# don't stage files to bindir, let target/linux/airoha/image/*.mk do that
define Package/u-boot/install
endef

define Build/InstallDev
	$(INSTALL_DIR) $(STAGING_DIR_IMAGE)
	$(INSTALL_DATA) $(PKG_BUILD_DIR)/u-boot.bin \
		$(STAGING_DIR_IMAGE)/$(BUILD_VARIANT)-u-boot.bin
	$(if $(LZMA_COMPRESS), $(INSTALL_DATA) $(PKG_BUILD_DIR)/u-boot.lzma \
		$(STAGING_DIR_IMAGE)/$(BUILD_VARIANT)-u-boot.lzma)
	$(INSTALL_DATA) $(PKG_BUILD_DIR)/u-boot.dtb \
		$(STAGING_DIR_IMAGE)/$(BUILD_VARIANT)-u-boot.dtb
endef

$(eval $(call BuildPackage/U-Boot))
