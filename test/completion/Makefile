# Run from src after make linux, optionally setting CHUGIN_DIR to test AudioIO.
include makefile.qt-linux

.PHONY: check-completion
check-completion: $(OBJECTS)
	$(CXX) $(CXXFLAGS) $(INCPATH) ../test/completion/editor.cpp $(filter-out qt-build/main.o,$(OBJECTS)) $(LIBS) -lQt6Test -o qt-build/check-completion
	QT_QPA_PLATFORM=offscreen qt-build/check-completion "$(CHUGIN_DIR)"
