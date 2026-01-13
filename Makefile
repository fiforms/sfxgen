CXX ?= g++
CXXFLAGS ?= -O3 -Wall -Wextra -std=c++17
LDFLAGS ?=

TARGET := sfxgen
SRC := sfxgen.cpp
OBJ := $(SRC:.cpp=.o)

.PHONY: all clean

all: $(TARGET)

$(TARGET): $(OBJ)
	$(CXX) $(CXXFLAGS) -o $@ $^ $(LDFLAGS)

%.o: %.cpp
	$(CXX) $(CXXFLAGS) -c -o $@ $<

clean:
	rm -f $(OBJ) $(TARGET)
