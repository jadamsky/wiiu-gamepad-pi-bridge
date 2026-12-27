# SPDX-License-Identifier: GPL-3.0-only
# Builds on the Pi and, for tests, on any Linux: make && make test
CXX ?= g++
CXXFLAGS ?= -O2 -g
FLAGS := -std=c++20 -Wall -Wextra -pthread -Ithird_party/toffee -Isrc
SOURCES := $(wildcard src/*.cpp)
OBJECTS := $(SOURCES:src/%.cpp=build/%.o) build/assets.o

build/padbridge: $(OBJECTS)
	$(CXX) $(CXXFLAGS) -pthread -o $@ $^

build/%.o: src/%.cpp | build
	$(CXX) $(CXXFLAGS) $(FLAGS) -MMD -c -o $@ $<

build/assets.o: src/assets.S $(wildcard assets/*.drc) | build
	$(CXX) -c -o $@ $<

build/tsf_test: tests/tsf_test.cpp src/tsf.h | build
	$(CXX) $(CXXFLAGS) $(FLAGS) -o $@ $<

build:
	mkdir -p build

test: build/tsf_test
	build/tsf_test

install: build/padbridge
	install -m 755 build/padbridge /usr/local/bin/padbridge

clean:
	rm -rf build

.PHONY: test install clean
-include $(OBJECTS:.o=.d)
