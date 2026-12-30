CXX_FLAGS=-O3 -std=c++11

ifeq ($(CXX),icpc)
CXX_FLAGS += -qopenmp -xhost 
else
ifeq ($(CXX),g++)
CXX_FLAGS += -fopenmp -march=native 
else
ifeq ($(CXX),clang++)
CXX_FLAGS += -fopenmp
endif
endif
endif

scalar: 
	${MAKE} clean 
	${MAKE} scalar2

scalar2: all

SRC=testframework.cpp ../benchmark/reference.cpp
OBJ=$(SRC:.cpp=.o)

INCLUDE_PATH=-I../src/ 
LIB_PATH=-L../lib/
LIBS=-lhptt

all: ${OBJ}
	${CXX} ${OBJ} ${LIB_PATH} ${LIBS} ${CXX_FLAGS} -o testframework.exe

outersize: outersize.o
	${CXX} outersize.o ${LIB_PATH} ${LIBS} ${CXX_FLAGS} -o outersize.exe

# largesize.exe allocates up to 45 GB
largesize: largesize.o
	${CXX} largesize.o ${LIB_PATH} ${LIBS} ${CXX_FLAGS} -o largesize.exe

%.o: %.cpp
	${CXX} ${CXX_FLAGS} ${INCLUDE_PATH} -c $< -o $@

clean:
	rm -rf *.o benchmark.exe outersize.exe largesize.exe
