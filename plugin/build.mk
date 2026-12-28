CXX = clang++
FLAGS = -std=c++23 -arch arm64 -mcpu=apple-m1 -DNDEBUG -O3 -fvisibility=hidden -Wno-deprecated-declarations -Inative -Ivendor/apple/include
APPLE = vendor/apple/src/AudioUnitSDK
SDK = $(patsubst $(APPLE)/%.cpp,build/obj/%.o,$(wildcard $(APPLE)/*.cpp))
LIB = source/target/release/libaster_live_source.a
FRAMEWORKS = -framework AudioToolbox -framework CoreFoundation -framework CoreMIDI -framework Accelerate
all: build/GrandAster build/check

# A mode switch must rebuild the adapter and the test host together.
ASTER_LOW_LATENCY ?= 1
build/au.o build/check: FLAGS += -DASTER_LOW_LATENCY=$(ASTER_LOW_LATENCY)
.PHONY: FORCE
build/latency-mode: FORCE
	@case "$(ASTER_LOW_LATENCY)" in 0|1) ;; *) echo "Use ASTER_LOW_LATENCY=0 or 1"; exit 1 ;; esac
	@echo "$(ASTER_LOW_LATENCY)" | cmp -s - $@ || echo "$(ASTER_LOW_LATENCY)" > $@

build/obj/%.o: $(APPLE)/%.cpp $(wildcard vendor/apple/include/AudioUnitSDK/*.h)
	$(CXX) $(FLAGS) -c $< -o $@
build/engine.o: native/engine.cpp $(wildcard native/*.hpp native/*.inc)
	$(CXX) $(FLAGS) -ffast-math -DPERIODIC -Wall -Wextra -Werror -c $< -o $@
build/au.o: plugin/au.cpp build/latency-mode $(wildcard plugin/*.hpp native/*.hpp)
	$(CXX) $(FLAGS) -Wall -Wextra -c $< -o $@
build/GrandAster: build/au.o build/engine.o $(SDK) $(LIB)
	$(CXX) $(FLAGS) -bundle -Wl,-dead_strip -Wl,-exported_symbol,_GrandAsterFactory $^ $(FRAMEWORKS) -o $@
build/check: tests/host.cpp tests/score.hpp plugin/latency.hpp build/latency-mode
	$(CXX) $(FLAGS) -Wall -Wextra -Werror $< $(FRAMEWORKS) -o $@
