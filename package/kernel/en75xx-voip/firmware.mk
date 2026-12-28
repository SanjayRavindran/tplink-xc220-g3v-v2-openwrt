#
# Firmware blobs for the EN75xx ProSLIC voice stack.
#
define Package/en75xx-proslic-firmware
  SECTION:=firmware
  CATEGORY:=Firmware
  TITLE:=ProSLIC DSP patches for EN75xx FXS
  DEPENDS:=+kmod-en75xx-slic-si3219x
endef

define Package/en75xx-proslic-firmware/description
 DSP patch images for the Skyworks ProSLIC parts, loaded by chipset,
 revision and BOM variant at probe time.
endef

define Package/en75xx-proslic-firmware/install
	$(INSTALL_DIR) $(1)/lib/firmware/en75xx/proslic
	$(INSTALL_DATA) $(EN75XX_VOIP_SOURCE_DIR)/firmware/proslic/*.fw \
		$(1)/lib/firmware/en75xx/proslic/
endef
