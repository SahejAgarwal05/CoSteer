CXX ?= c++
CXXFLAGS ?= -O2 -std=c++17 -Wall -Wextra -Wpedantic
WEB_ROOT := $(abspath public)

.PHONY: all test clean
all: build/robot_server

build/robot_server: main.cpp game.hpp vendor/httplib.h vendor/json.hpp
	mkdir -p build
	$(CXX) $(CXXFLAGS) -pthread -DROBOT_WEB_ROOT='"$(WEB_ROOT)"' main.cpp -o $@

build/game_test: tests/game_test.cpp game.hpp vendor/json.hpp
	mkdir -p build
	$(CXX) $(CXXFLAGS) tests/game_test.cpp -o $@

test: build/robot_server build/game_test
	./build/game_test
	python3 tests/integration.py

clean:
	$(RM) build/robot_server build/game_test
