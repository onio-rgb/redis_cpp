EXEC_FILES := server client
all: $(EXEC_FILES)
%: %.cpp
	g++ -Wall -Werror -g -Og $< -o $@
clean:
	rm -f $(EXEC_FILES)