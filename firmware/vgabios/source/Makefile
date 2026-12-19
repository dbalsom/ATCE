SHELL = /bin/sh

CC      = gcc
CFLAGS  = -g -O2 -Wall -Wstrict-prototypes
LDFLAGS = 

GCC = gcc
BCC = bcc
AS86 = as86

# The standard VGA ROM defaults to the VirtualXT instruction set.
CPU ?= 8086
ifeq ($(CPU),286)
CPU_FLAGS = -DVGABIOS_AT
CPU_SUFFIX = .at
CPU_SED = -f at-shifts.sed
else ifneq ($(CPU),8086)
$(error Unsupported CPU '$(CPU)'. Use CPU=8086 or CPU=286)
endif

VGA_BASE = vgabios$(CPU_SUFFIX)$(DEBUG_SUFFIX)
VGA_ROM = VGABIOS-lgpl-latest$(CPU_SUFFIX)$(DEBUG_SUFFIX).bin

RELEASE = `pwd | sed "s-.*/--"`
RELDATE = `date '+%d %b %Y'`
RELVERS ?= 0.7-atce

VGABIOS_VERS ?= "-DVGABIOS_VERS=\"$(RELVERS)\""
VGABIOS_DATE = "-DVGABIOS_DATE=\"$(RELDATE)\""

all: bios

bios: vgabios.bin vgabios.debug.bin

cirrus-bios: vgabios-cirrus.bin vgabios-cirrus.debug.bin

clean:
	/bin/rm -f  biossums vbetables-gen vbetables.h *.o *.s *.ld86 \
          temp.awk.* vgabios*.orig _vgabios*.c core vgabios*.bin vgabios*.txt $(RELEASE).bin *.bak \
          VGABIOS-lgpl-latest.at.bin VGABIOS-lgpl-latest.at.debug.bin

dist-clean: clean

release: 
	$(MAKE) bios cirrus-bios
	/bin/rm -f  *.o *.s *.ld86 \
          temp.awk.* vgabios.*.orig _vgabios_.*.c core *.bak .#*
	cp VGABIOS-lgpl-latest$(CPU_SUFFIX).bin ../$(RELEASE)$(CPU_SUFFIX).bin
	cp VGABIOS-lgpl-latest$(CPU_SUFFIX).debug.bin ../$(RELEASE)$(CPU_SUFFIX).debug.bin
	cp VGABIOS-lgpl-latest.cirrus.bin ../$(RELEASE).cirrus.bin
	cp VGABIOS-lgpl-latest.cirrus.debug.bin ../$(RELEASE).cirrus.debug.bin
	tar czvf ../$(RELEASE).tgz --exclude CVS -C .. $(RELEASE)/

.PHONY: vgabios.bin vgabios.debug.bin
vgabios.debug.bin: DEBUG_SUFFIX = .debug
vgabios.debug.bin: DEBUG_FLAGS = -DDEBUG
vgabios.bin vgabios.debug.bin: biossums vgabios.c vgabios.h at-int10.h vgafonts.h vgatables.h vbe.h vbe.c vbetables.h
	$(GCC) -E -P vgabios.c $(VGABIOS_VERS) $(CPU_FLAGS) $(DEBUG_FLAGS) $(VGABIOS_DATE) > _$(VGA_BASE)_.c
	$(BCC) -o $(VGA_BASE).s -C-c -D__i86__ -S -0 _$(VGA_BASE)_.c
	sed -e 's/^\.text//' -e 's/^\.data//' $(CPU_SED) $(VGA_BASE).s > _$(VGA_BASE)_.s
	$(AS86) _$(VGA_BASE)_.s -b $(VGA_BASE).bin -u -w- -g -0 -j -O -l $(VGA_BASE).txt
	rm -f _$(VGA_BASE)_.s _$(VGA_BASE)_.c $(VGA_BASE).s
	./biossums $(VGA_BASE).bin
	mv $(VGA_BASE).bin $(VGA_ROM)
	ls -l $(VGA_ROM)

vgabios-cirrus.bin: vgabios.c vgabios.h vgafonts.h vgatables.h clext.c
	$(GCC) -E -P vgabios.c $(VGABIOS_VERS) -DCIRRUS -DPCIBIOS $(VGABIOS_DATE) > _vgabios-cirrus_.c
	$(BCC) -o vgabios-cirrus.s -C-c -D__i86__ -S -0 _vgabios-cirrus_.c
	sed -e 's/^\.text//' -e 's/^\.data//' vgabios-cirrus.s > _vgabios-cirrus_.s
	$(AS86) _vgabios-cirrus_.s -b vgabios-cirrus.bin -u -w- -g -0 -j -O -l vgabios.cirrus.txt
	rm -f _vgabios-cirrus_.s _vgabios-cirrus_.c vgabios-cirrus.s
	mv vgabios-cirrus.bin VGABIOS-lgpl-latest.cirrus.bin
	./biossums VGABIOS-lgpl-latest.cirrus.bin
	ls -l VGABIOS-lgpl-latest.cirrus.bin

vgabios-cirrus.debug.bin: vgabios.c vgabios.h vgafonts.h vgatables.h clext.c
	$(GCC) -E -P vgabios.c $(VGABIOS_VERS) -DCIRRUS -DCIRRUS_DEBUG -DPCIBIOS $(VGABIOS_DATE) > _vgabios-cirrus-debug_.c
	$(BCC) -o vgabios-cirrus-debug.s -C-c -D__i86__ -S -0 _vgabios-cirrus-debug_.c
	sed -e 's/^\.text//' -e 's/^\.data//' vgabios-cirrus-debug.s > _vgabios-cirrus-debug_.s
	$(AS86) _vgabios-cirrus-debug_.s -b vgabios.cirrus.debug.bin -u -w- -g -0 -j -O -l vgabios.cirrus.debug.txt
	rm -f _vgabios-cirrus-debug_.s _vgabios-cirrus-debug_.c vgabios-cirrus-debug.s
	mv vgabios.cirrus.debug.bin VGABIOS-lgpl-latest.cirrus.debug.bin
	./biossums VGABIOS-lgpl-latest.cirrus.debug.bin
	ls -l VGABIOS-lgpl-latest.cirrus.debug.bin

biossums: biossums.c
	$(CC) -o biossums biossums.c

vbetables-gen: vbetables-gen.c
	$(CC) -o vbetables-gen vbetables-gen.c

vbetables.h: vbetables-gen
	./vbetables-gen > $@
