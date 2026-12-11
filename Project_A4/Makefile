CXX ?= g++
FLAGS = -std=c++20 -pthread -Wall -Wextra
.PHONY: all tsan clean
all: bin/a4
bin/a4: src/main.cpp src/hash_table.hpp
	mkdir -p bin
	$(CXX) $(FLAGS) -O3 -DNDEBUG src/main.cpp -o $@
tsan: bin/a4_tsan
bin/a4_tsan: src/main.cpp src/hash_table.hpp
	mkdir -p bin
	$(CXX) $(FLAGS) -O1 -g -fsanitize=thread -fno-omit-frame-pointer src/main.cpp -o $@
clean:
	rm -rf bin
