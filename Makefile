# Compatibility entry points; CMake owns sources, dependencies and tests.
CMAKE ?= cmake
BUILD_DIR ?= build
CMAKE_ARGS ?= -DCMAKE_BUILD_TYPE=Release

all: cryget-desktop

configure:
	$(CMAKE) -S . -B "$(BUILD_DIR)" $(CMAKE_ARGS)

cryget-desktop cryget-core-test cryget-player-test cryget-mux-test: configure
	$(CMAKE) --build "$(BUILD_DIR)" --target $@
	ln -sf "$(abspath $(BUILD_DIR))/$@" "$@"

test: configure
	$(CMAKE) --build "$(BUILD_DIR)"
	ctest --test-dir "$(BUILD_DIR)" --output-on-failure

clean:
	$(CMAKE) --build "$(BUILD_DIR)" --target clean
	rm -f cryget-desktop cryget-core-test cryget-player-test cryget-mux-test

.PHONY: all configure test clean cryget-desktop cryget-core-test cryget-player-test cryget-mux-test
