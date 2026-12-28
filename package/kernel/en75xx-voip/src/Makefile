# SPDX-License-Identifier: GPL-2.0
#
# Out-of-tree build of the EN75xx voice stack (XC220-G3v v2: OSLEC + Si32192).
#
obj-m += en75xx-lec.o
obj-m += en75xx-pcm.o
obj-m += en75xx-voice.o
obj-m += en75xx-zsi.o
obj-m += en75xx-isi-spi.o
obj-m += en75xx-slic-si3219x.o

en75xx-lec-objs            := ../vendor/oslec/echo.o
en75xx-pcm-objs            := en75xx_pcm.o
en75xx-voice-objs          := en75xx_voice_core.o
en75xx-zsi-objs            := en75xx_zsi.o
en75xx-isi-spi-objs        := en75xx_isi_spi.o

PROSLIC_DIR := ../vendor/proslic
en75xx-slic-si3219x-objs   := en75xx_slic_si3219x.o en75xx_proslic_fw.o \
	$(PROSLIC_DIR)/src/proslic.o \
	$(PROSLIC_DIR)/src/si_voice.o \
	$(PROSLIC_DIR)/src/si_voice_version.o \
	$(PROSLIC_DIR)/src/si3219x_intf.o \
	$(PROSLIC_DIR)/custom/si3219x_LCCB_constants.o

ccflags-y += -I$(src)/../vendor/oslec
ccflags-y += -I$(src)/../include
ccflags-y += -I$(src)/$(PROSLIC_DIR)/inc
ccflags-y += -I$(src)/$(PROSLIC_DIR)/custom
ccflags-y += -DSI3219X -DPROSLIC_LINUX_KERNEL

CFLAGS_proslic.o                  += -Wno-unused-but-set-variable
CFLAGS_proslic.o                  += -Wno-missing-prototypes
CFLAGS_si3219x_intf.o             += -Wno-unused-but-set-variable
