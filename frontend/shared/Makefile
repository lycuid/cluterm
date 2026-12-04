include ../../config.mk

I_DIR:=.
O_DIR:=$(BUILD)/cache

override CFLAGS+= $(FLAGS) $(DEFINE) -D_GNU_SOURCE -I$(I_DIR) -I../../lib/include

$(O_DIR)/%.o: $(I_DIR)/%.c $(I_DIR)/%.h ; @mkdir -p $(@D)
	$(CC) $(CFLAGS) -c -o $@ $<

.PHONY: clean
clean: ; rm -rf $(BUILD)
