# Makefile - builds both chat systems
#
#   sudo apt install g++ make libfltk1.3-dev      (Ubuntu / Debian / WSL2)
#   make            build everything
#   make clean      delete the executables

CXX      := g++
CXXFLAGS := -std=c++17 -Wall -Wextra -O2 -pthread
FLTK_CXX := $(shell fltk-config --cxxflags)
FLTK_LD  := $(shell fltk-config --ldflags)

all: socket_server socket_client shm_client

# ---- Part A : Sockets + Multithreading -------------------------------------
socket_server: socket_chat/server.cpp socket_chat/net_utils.hpp
	$(CXX) $(CXXFLAGS) $< -o $@

socket_client: socket_chat/client_gui.cpp socket_chat/chat_client.cpp \
               socket_chat/chat_client.hpp socket_chat/net_utils.hpp common/chat_window.hpp
	$(CXX) $(CXXFLAGS) $(FLTK_CXX) socket_chat/client_gui.cpp socket_chat/chat_client.cpp \
	       -o $@ $(FLTK_LD)

# ---- Part B : Shared Memory + Semaphores -----------------------------------
shm_client: shm_chat/shm_gui.cpp shm_chat/shm_chat.cpp shm_chat/shm_chat.hpp common/chat_window.hpp
	$(CXX) $(CXXFLAGS) $(FLTK_CXX) shm_chat/shm_gui.cpp shm_chat/shm_chat.cpp \
	       -o $@ $(FLTK_LD) -lrt

clean:
	rm -f socket_server socket_client shm_client

.PHONY: all clean
