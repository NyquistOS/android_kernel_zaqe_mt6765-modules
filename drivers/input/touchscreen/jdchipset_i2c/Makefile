ccflags-y += -I$(srctree)/drivers/misc/mediatek/include/mt-plat/
ccflags-y += -I$(srctree)/drivers/misc/mediatek/include/mt-plat/$(MTK_PLATFORM)/include/
ccflags-y += -I$(srctree)/fs
ccflags-y += -I$(srctree)/drivers/gpu/drm/mediatek/mediatek_v2/

# Makefile for the Jadard touchscreen drivers.
ccflags-y += -DCONFIG_TOUCHSCREEN_JADARD_DEBUG=y
ccflags-y += -DCONFIG_TOUCHSCREEN_JADARD_SORTING=y
ccflags-y += -DCONFIG_JD_DB=y

ifeq ($(TARGET_BUILD_VARIANT), user)
	ccflags-y += -D__JADARD_GKI__
endif

	ccflags-y += -D__JADARD_KMODULE__
	jdchipset_i2c-objs := jadard_module.o
	jdchipset_i2c-objs += jadard_ic_JD9366T.o
	jdchipset_i2c-objs += jadard_common.o jadard_platform.o
	jdchipset_i2c-objs += jadard_debug.o
	jdchipset_i2c-objs += jadard_sorting.o
	obj-m += jdchipset_i2c.o

