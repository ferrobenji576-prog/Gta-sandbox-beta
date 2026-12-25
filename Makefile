EE_BIN  = demo.elf
EE_OBJS = main.o
EE_LIBS = -lgskit -ldmakit -lpad -lpng -lz -lm -lc

include $(PS2SDK)/samplesdk/Makefile.pref
include $(PS2SDK)/samplesdk/Makefile.eeglobal
