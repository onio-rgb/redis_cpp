EXEC_FILES := server client
CXXFLAGS := -Wall -Werror -g -Og

all: $(EXEC_FILES)

server: server.cpp hashtable.cpp hashtable.h avl.cpp avl.h zset.cpp zset.h list.h heap.cpp heap.h
	g++ $(CXXFLAGS) server.cpp hashtable.cpp avl.cpp zset.cpp heap.cpp -o $@

client: client.cpp
	g++ $(CXXFLAGS) $< -o $@

clean:
	rm -f $(EXEC_FILES)
