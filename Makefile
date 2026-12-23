# Makefile  (build Switch: devkitPro + libnx). Tabs nas receitas!
DEVKITPRO ?= /opt/devkitpro
LIBNX     := $(DEVKITPRO)/libnx
CXX       := $(DEVKITPRO)/devkitA64/bin/aarch64-none-elf-g++

ARCH     := -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE
CXXFLAGS := -O3 -g -Wall -Wextra -std=gnu++17 -ffunction-sections -ffp-contract=off \
            $(ARCH) -D__SWITCH__ -I$(LIBNX)/include -Isrc
LDFLAGS  := -specs=$(LIBNX)/switch.specs -g $(ARCH) -Wl,-Map,build/switch/urban-reign-novo.map
LIBS     := -L$(LIBNX)/lib -lnx

SRC := src/platform/switch_main.cpp
OBJ := $(SRC:%.cpp=build/switch/%.o)

.PHONY: all clean
all: build/switch/urban-reign-novo.nro

build/switch/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(CXX) -MMD -MP $(CXXFLAGS) -c $< -o $@

build/switch/urban-reign-novo.elf: $(OBJ)
	$(CXX) $(LDFLAGS) $(OBJ) $(LIBS) -o $@

build/switch/%.nro: build/switch/%.elf
	$(DEVKITPRO)/tools/bin/elf2nro $< $@

clean:
	rm -rf build/switch

-include $(OBJ:.o=.d)
