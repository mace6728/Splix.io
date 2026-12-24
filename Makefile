CXX = g++
CXXFLAGS = -std=c++20 -Wall -Wextra -O2 -pthread $(EXTRA)

PROGS = server client

.PHONY: all clean test fuzz bench

all: $(PROGS)

client: client.cpp utils.cpp replica.cpp game.cpp header.h replica.h game.h
	$(CXX) $(CXXFLAGS) $(filter %.cpp,$^) -o $@ -lncursesw

server: server.cpp game.cpp game.h
	$(CXX) $(CXXFLAGS) $(filter %.cpp,$^) -o $@

tests/unit: tests/unit.cpp game.cpp replica.cpp game.h replica.h
	$(CXX) $(CXXFLAGS) $(filter %.cpp,$^) -o $@

bench/loadgen: bench/loadgen.cpp
	$(CXX) $(CXXFLAGS) $^ -o $@

bench/capture: bench/capture.cpp game.cpp game.h
	$(CXX) $(CXXFLAGS) $(filter %.cpp,$^) -o $@

# Needs clang.
tests/fuzz: tests/fuzz.cpp game.cpp replica.cpp game.h replica.h
	clang++ -std=c++20 -g -O1 -fsanitize=fuzzer,address,undefined $(filter %.cpp,$^) -o $@

test: tests/unit server client
	./tests/unit
	python3 -m unittest discover -s tests -v

fuzz: tests/fuzz
	./tests/fuzz -max_total_time=60

bench: server bench/loadgen bench/capture
	python3 bench/run.py

clean:
	rm -f $(PROGS) tests/unit tests/fuzz bench/loadgen bench/capture
