# İşletim Sistemleri 2026-2027 Güz Dönem Projesi - Grup 44
#
#   make            programı derler (bin/prodcons)
#   make run        ödevdeki örnek yapılandırmayı çalıştırır
#   make test       birim testleri ve sistem testleri
#   make deneyler   beş deneyi çalıştırır (her biri 60 s)
#   make -j5 deneyler   deneyleri aynı anda çalıştırır (~1 dakika)
#   make ekdeneyler  Deney 3'ün karşılaştırma koşuları
#   make clean      derleme çıktılarını siler

CC      ?= gcc
ifeq ($(origin CC),default)
CC      := gcc
endif
CFLAGS  ?= -O2 -g
CFLAGS  += -std=c11 -Wall -Wextra -Wpedantic -D_GNU_SOURCE -Isrc -pthread -MMD -MP
LDFLAGS += -pthread

# Windows'ta milisaniye hassasiyetli zamanlayıcı için winmm gerekir; -static
# ile üretilen .exe başka bir DLL olmadan çalışır.
ifeq ($(OS),Windows_NT)
EXE     := .exe
CFLAGS  += -D__USE_MINGW_ANSI_STDIO=1
LDFLAGS += -static
LDLIBS  += -lwinmm
endif

APP      := bin/prodcons$(EXE)
UNIT     := bin/birim_test$(EXE)
SRC      := $(wildcard src/*.c) $(wildcard src/common/*.c)
OBJ      := $(SRC:src/%.c=build/%.o)
TEST_OBJ := build/tests/birim_test.o
DENEYLER := deney1 deney2 deney3 deney4 deney5
# Deney 3 için karşılaştırma koşuları
EKDENEY  := deney3_guvenli deney3_kurtarmasiz deney3_tarama10 deney3_tarama200 bos_tampon_dayanikliligi

.PHONY: all run test deneyler ekdeneyler clean $(DENEYLER) $(EKDENEY)

all: $(APP)

$(APP): $(OBJ)
	@mkdir -p $(@D)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

build/%.o: src/%.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -c -o $@ $<

# Birim testleri main.o dışındaki tüm modülleri kullanır.
$(TEST_OBJ): tests/birim_test.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -c -o $@ $<

$(UNIT): $(TEST_OBJ) $(filter-out build/main.o,$(OBJ))
	@mkdir -p $(@D)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

run: $(APP)
	./$(APP) configs/ornek.conf

test: $(APP) $(UNIT)
	./$(UNIT)
	sh tests/sistem_test.sh ./$(APP)

deneyler: $(DENEYLER)
ekdeneyler: $(EKDENEY)

$(DENEYLER) $(EKDENEY): $(APP)
	@mkdir -p results/log
	@rm -f results/$@.csv
	./$(APP) configs/$@.conf -q -l results/log/$@.log -c results/$@.csv > results/$@_terminal.txt
	@echo "$@ bitti: results/$@_terminal.txt"

clean:
	rm -rf build bin

-include $(OBJ:.o=.d) $(TEST_OBJ:.o=.d)
