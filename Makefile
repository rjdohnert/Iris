CC ?= clang
CXX ?= clang++
CFLAGS ?= -O2
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wpedantic -pthread

SRCDIR = src
BINDIR = bin
HEADERS = $(wildcard $(SRCDIR)/*.h)
LUA_HEADERS = $(wildcard $(SRCDIR)/lua/*.h)

SOURCES = $(SRCDIR)/iris.cpp \
          $(SRCDIR)/iris_app.cpp \
          $(SRCDIR)/iris_console.cpp \
          $(SRCDIR)/iris_editor.cpp \
          $(SRCDIR)/iris_file_io.cpp \
          $(SRCDIR)/iris_fuzzy.cpp \
          $(SRCDIR)/iris_git.cpp \
          $(SRCDIR)/iris_grep.cpp \
          $(SRCDIR)/iris_largefile.cpp \
          $(SRCDIR)/iris_lsp.cpp \
          $(SRCDIR)/iris_pipe.cpp \
          $(SRCDIR)/iris_script.cpp \
          $(SRCDIR)/iris_theme.cpp

LUA_OBJ = $(SRCDIR)/lua_all.o

TARGET = $(BINDIR)/iris
TEST_TARGET = $(BINDIR)/test_tiers

TEST_SOURCES = tests/test_tiers.cpp \
               $(SRCDIR)/iris_fuzzy.cpp \
               $(SRCDIR)/iris_git.cpp \
               $(SRCDIR)/iris_grep.cpp \
               $(SRCDIR)/iris_file_io.cpp \
               $(SRCDIR)/iris_largefile.cpp \
               $(SRCDIR)/iris_lsp.cpp \
               $(SRCDIR)/iris_console.cpp \
               $(SRCDIR)/iris_theme.cpp

all: $(TARGET)

$(LUA_OBJ): $(SRCDIR)/lua_all.c $(LUA_HEADERS)
	$(CC) $(CFLAGS) -DLUA_USE_LINUX -c $< -o $@

$(TARGET): $(SOURCES) $(HEADERS) $(LUA_OBJ)
	@mkdir -p $(BINDIR)
	$(CXX) $(CXXFLAGS) $(SOURCES) $(LUA_OBJ) -ldl -lm -o $(TARGET)
	@echo "[iris] Built $(TARGET) successfully."

$(TEST_TARGET): $(TEST_SOURCES) $(HEADERS)
	@mkdir -p $(BINDIR)
	$(CXX) $(CXXFLAGS) -I$(SRCDIR) $(TEST_SOURCES) -ldl -lm -o $(TEST_TARGET)
	@echo "[iris] Built $(TEST_TARGET) successfully."

test: $(TEST_TARGET)
	@echo "[iris] Running modular test suite..."
	@$(TEST_TARGET)

check: test

clean:
	rm -f $(TARGET) $(TEST_TARGET) $(SRCDIR)/iris $(SRCDIR)/*.o
	@echo "[iris] Clean complete."

.PHONY: all test check clean
