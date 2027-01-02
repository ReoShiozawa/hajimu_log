HAJIMU ?= ../../../jp/nihongo
CXXFLAGS ?= -O2 -Wall -Wextra -std=c++17
TARGET := hajimu_log.hjp
ifeq ($(OS),Windows_NT)
LDFLAGS += -static
else
LDLIBS += -pthread
endif
.PHONY: all test
all: $(TARGET)
$(TARGET): plugin.cpp $(wildcard *.hpp *.h) Makefile
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -I. -fPIC -shared plugin.cpp $(LDFLAGS) $(LDLIBS) -o $@
test: all
	python3 -X utf8 tests/regression.py "$(HAJIMU)"
	python3 -X utf8 tests/job_audit.py "$(HAJIMU)"
	python3 -X utf8 tests/operation_audit.py "$(HAJIMU)"
