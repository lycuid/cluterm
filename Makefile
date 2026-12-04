include config.mk

BIN:=$(BUILD)/bin/$(NAME)

build: ;
	$(MAKE) frontend/sdl2 \
		CFLAGS="-DDEBUG_LVL=0 -Ofast $(CFLAGS)"

debug: ;
	$(MAKE) frontend/sdl2 \
		CFLAGS="-DDEBUG_LVL=2 -fsanitize=undefined,address -ggdb -O0 $(CFLAGS)" \
		LDFLAGS="-fsanitize=undefined,address $(LDFLAGS)"

.PHONY: lib
lib:
	$(MAKE) -C $@

.PHONY: lib/tests
lib/tests: lib;
	$(MAKE) -C $@

.PHONY: frontend/sdl2
frontend/sdl2: lib
	$(MAKE) -C $@
	mkdir -p $(shell dirname $(BIN))
	cp $@/$(BIN) $(BIN)

.PHONY: run clean
run: ; ./$(BIN) 2>&1 | tee cluterm-out.txt

clean: ; rm -rf $(BUILD)
	$(MAKE) -C lib $@
	$(MAKE) -C lib/tests $@
	$(MAKE) -C frontend/sdl2 $@
	$(MAKE) -C frontend/shared $@
