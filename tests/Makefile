# The test modules, from their source. Needs binutils for m68k.
M68K = m68k-linux-gnu-

%.mod: %.s ../tools/mkmodule.py
	$(M68K)as -m68000 -o $*.o $<
	$(M68K)objcopy -O binary -j .text $*.o $*.bin
	python3 ../tools/mkmodule.py $*.bin $@
	rm $*.o $*.bin

pairsame.mod pairnew.mod: pairdata.s ../tools/mkmodule.py
	$(M68K)as -m68000 --defsym REVISION=$(if $(filter pairnew.mod,$@),2,1) --defsym CONTENTS=$(if $(filter pairnew.mod,$@),0x22222222,0x33333333) -o $@.o $<
	$(M68K)objcopy -O binary -j .text $@.o $@.bin
	python3 ../tools/mkmodule.py $@.bin $@
	rm $@.o $@.bin

# The same with its picture in a file on the disc, and two processes that take turns.
foxdisc.mod family.mod white.mod: fox.s fox.pal fox.top ../tools/mkmodule.py
	$(M68K)as -m68000 --defsym DISC=1 --defsym $(if $(filter foxdisc.mod,$@),ALONE,$(if $(filter white.mod,$@),WHITE,FAMILY))=1 -o $@.o fox.s
	$(M68K)objcopy -O binary -j .text $@.o $@.bin
	python3 ../tools/mkmodule.py $@.bin $@
	rm $@.o $@.bin

# The picture of fox.s. This one needs numpy and Pillow for Python too.
fox.mod: fox.rl7
fox.rl7: fox.py
	python3 fox.py .

all: hello.mod fox.mod files.mod play.mod song.mod maps.mod ring.mod pair.mod pairdata.mod pairsame.mod pairnew.mod calls.mod foxdisc.mod family.mod white.mod aurora.mod scenes.mod iris.mod walk.mod walkcode.mod
.PHONY: all

# The figures of walk.s as code, eight pictures of each.
walkcode.mod: walk.s ../tools/mkmodule.py
	$(M68K)as -m68000 --defsym FRAMES=8 -o walkcode.o $<
	$(M68K)objcopy -O binary -j .text walkcode.o walkcode.bin
	python3 ../tools/mkmodule.py walkcode.bin $@
	rm walkcode.o walkcode.bin
