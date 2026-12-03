CXX      = g++
CXXFLAGS = -std=c++20 -Wall -Wextra -g
# Where the project's headers are. Kept out of CXXFLAGS, so overriding
# CXXFLAGS (as CI does, to add -Werror) can't drop them.
INCLUDES = -Isrc/common -Isrc/core -Isrc/bot -Isrc/tui -Isrc/frontend
LDLIBS   = -lsodium

# Code shared by the client, the server and the tests
COMMON_SRCS = src/common/net.cpp src/common/crypto.cpp
COMMON_HDRS = src/common/net.hpp src/common/crypto.hpp

# The headless bot client, used by the tests and the load generator
BOT_SRCS = src/bot/botclient.cpp
BOT_HDRS = src/bot/botclient.hpp

# Startup shared by both front ends: profile, connecting, login, chat name
FRONTEND_SRCS = src/frontend/startup.cpp
FRONTEND_HDRS = src/frontend/startup.hpp

# The full-screen front end's state: what each pane shows (no drawing, so it is unit-tested)
TUI_SRCS = src/tui/uistate.cpp src/tui/inputstate.cpp
TUI_HDRS = src/tui/uistate.hpp src/tui/inputstate.hpp

# The full-screen front end's drawing and main loop (ncurses)
TANGO_SRCS = src/tui/tango.cpp src/tui/screen.cpp src/tui/view.cpp
TANGO_HDRS = src/tui/screen.hpp src/tui/view.hpp

# ncurses with wide-character support, for UTF-8 text. On macOS the system
# library already has it and is called plain ncurses.
ifeq ($(shell uname -s),Darwin)
NCURSES_LIBS = -lncurses
else
NCURSES_LIBS = -lncursesw
endif

# The client's logic, with no I/O: used by the terminal client (and the tests)
CORE_SRCS = src/core/util.cpp src/core/contacts.cpp src/core/handshake.cpp src/core/chatcore.cpp
CORE_HDRS = src/core/util.hpp src/core/contacts.hpp src/core/handshake.hpp src/core/chatcore.hpp

TEST_FLAGS = $(CXXFLAGS) -fsanitize=address,undefined -fno-sanitize-recover=all
TEST_SRCS  = $(wildcard tests/test_*.cpp)

# The load generator is built optimised and without sanitizers,
# because we want to measure the server, not the tool's own overhead.
LOADGEN_FLAGS = -std=c++20 -Wall -Wextra -O2 -pthread

# The server built with ThreadSanitizer, which reports data races between its
# threads. Only for the load test: it runs several times slower.
TSAN_FLAGS = $(CXXFLAGS) -O1 -fsanitize=thread

all: server client tango

server: src/server/server.cpp $(COMMON_SRCS) $(COMMON_HDRS)
	$(CXX) $(INCLUDES) $(CXXFLAGS) src/server/server.cpp $(COMMON_SRCS) -o server $(LDLIBS)

client: src/terminal/client.cpp $(FRONTEND_SRCS) $(FRONTEND_HDRS) $(CORE_SRCS) $(CORE_HDRS) $(COMMON_SRCS) $(COMMON_HDRS)
	$(CXX) $(INCLUDES) $(CXXFLAGS) src/terminal/client.cpp $(FRONTEND_SRCS) $(CORE_SRCS) $(COMMON_SRCS) -o client $(LDLIBS)

tango: $(TANGO_SRCS) $(TANGO_HDRS) $(TUI_SRCS) $(TUI_HDRS) $(FRONTEND_SRCS) $(FRONTEND_HDRS) $(CORE_SRCS) $(CORE_HDRS) $(COMMON_SRCS) $(COMMON_HDRS)
	$(CXX) $(INCLUDES) $(CXXFLAGS) $(TANGO_SRCS) $(TUI_SRCS) $(FRONTEND_SRCS) $(CORE_SRCS) $(COMMON_SRCS) -o tango $(LDLIBS) $(NCURSES_LIBS)

run_tests: $(TEST_SRCS) $(BOT_SRCS) $(BOT_HDRS) $(TUI_SRCS) $(TUI_HDRS) $(CORE_SRCS) $(CORE_HDRS) $(COMMON_SRCS) $(COMMON_HDRS)
	$(CXX) $(INCLUDES) $(TEST_FLAGS) $(TEST_SRCS) $(BOT_SRCS) $(TUI_SRCS) $(CORE_SRCS) $(COMMON_SRCS) -o run_tests $(LDLIBS)

loadgen: tools/loadgen.cpp $(BOT_SRCS) $(BOT_HDRS) $(COMMON_SRCS) $(COMMON_HDRS)
	$(CXX) $(INCLUDES) $(LOADGEN_FLAGS) tools/loadgen.cpp $(BOT_SRCS) $(COMMON_SRCS) -o loadgen $(LDLIBS)

test: run_tests server
	./run_tests

server_tsan: src/server/server.cpp $(COMMON_SRCS) $(COMMON_HDRS)
	$(CXX) $(INCLUDES) $(TSAN_FLAGS) src/server/server.cpp $(COMMON_SRCS) -o server_tsan $(LDLIBS)

# every loadgen mode against the ThreadSanitizer server; fails on any lost,
# reordered or misdelivered message, and on any data race
loadtest: server_tsan loadgen
	bash tools/loadtest.sh ./server_tsan ./loadgen

clean:
	rm -f server client tango run_tests loadgen server_tsan server_test.log

.PHONY: all clean test loadtest