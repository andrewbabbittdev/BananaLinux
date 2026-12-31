# banana-ui's objects without its main, as a library: Peanuts uses the menu's keyboard. Read after ui/Makefile.
PN_UI_OBJ = $(filter-out $(OBJ_DIR)/src/main.o,$(UI_OBJ)) $(RC_OBJ) $(OBJ_DIR)/pn-stb.o

# (the image loaders main.cpp otherwise provides)
$(OBJ_DIR)/pn-stb.o: $(PN_DIR)/ui-stb.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -Ithird_party -w -c -o $@ $<

$(PN_UI_LIB): $(PN_UI_OBJ)
	rm -f $@
	$(AR) rcs $@ $(PN_UI_OBJ)
