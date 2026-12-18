CC = gcc
CPPFLAGS += -D_POSIX_C_SOURCE=200809L -D_XOPEN_SOURCE=700
CFLAGS ?= -std=c11 -O2 -g -Wall -Wextra -Wpedantic -Wformat=2 -Wshadow
LDLIBS_GUI = -lglut -lGL -lm
LDLIBS_CORE = -lm

# civil_status forks, then each child exec()s one of these programs.
PROGRAMS = civil_status counter families gui

COMMON  = config.o ipc.o
SUPER_OBJ   = main.o families.o $(COMMON)
COUNTER_OBJ = child_counter.o counters.o families.o $(COMMON)
FAMILIES_OBJ = child_families.o families.o $(COMMON)
GUI_OBJ     = child_gui.o gui.o families.o $(COMMON)

.PHONY: all clean run

all: $(PROGRAMS)

civil_status: $(SUPER_OBJ)
	$(CC) $(LDFLAGS) -o $@ $(SUPER_OBJ) $(LDLIBS_CORE)

counter: $(COUNTER_OBJ)
	$(CC) $(LDFLAGS) -o $@ $(COUNTER_OBJ) $(LDLIBS_CORE)

families: $(FAMILIES_OBJ)
	$(CC) $(LDFLAGS) -o $@ $(FAMILIES_OBJ) $(LDLIBS_CORE)

gui: $(GUI_OBJ)
	$(CC) $(LDFLAGS) -o $@ $(GUI_OBJ) $(LDLIBS_GUI)

%.o: %.c common.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

child_counter.o: child_main.c common.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -DROLE_COUNTER -c $< -o $@
child_families.o: child_main.c common.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -DROLE_FAMILIES -c $< -o $@
child_gui.o: child_main.c common.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -DROLE_GUI -c $< -o $@

run: all
	./civil_status config.txt

clean:
	$(RM) *.o $(PROGRAMS)
