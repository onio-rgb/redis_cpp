EXEC_FILES := server client
CXXFLAGS := -Wall -Werror -g -Og

all: $(EXEC_FILES)

server: server.cpp hashtable.cpp hashtable.h
	g++ $(CXXFLAGS) server.cpp hashtable.cpp -o $@

client: client.cpp
	g++ $(CXXFLAGS) $< -o $@

clean:
	rm -f $(EXEC_FILES)
