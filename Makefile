CXX = g++
CXXFLAGS = -Wall -Wextra -O2

PROGS = server client

.PHONY: all clean

all: $(PROGS)

client: client.cpp utils.cpp
	$(CXX) $(CXXFLAGS) $^ -o $@ -lncursesw

server: server.cpp
	$(CXX) $(CXXFLAGS) $^ -o $@

clean:
	rm -f $(PROGS)
