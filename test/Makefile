# Host tests for the platform-independent core.
#   make LIBLTC=/path/to/libltc/src      (default: ./libltc/src, see `make libltc`)
LIBLTC ?= libltc/src
CXXFLAGS = -std=c++17 -O2 -Wall -Wextra -I$(LIBLTC)
CFLAGS = -O2 -I$(LIBLTC)
LTC_OBJS = build/ltc.o build/decoder.o build/encoder.o build/timecode.o

all: test

libltc:
	# pinned so an upstream change cannot break CI (v1.3.2 = bf84b01)
	git clone --depth 1 --branch v1.3.2 https://github.com/x42/libltc.git

build:
	mkdir -p build

build/%.o: $(LIBLTC)/%.c | build
	$(CC) $(CFLAGS) -c $< -o $@

build/test_core: test_core.cpp ../components/ltc_gen/ltc_core.h ../components/ltc_gen/ltc_sched.h ../components/ltc_gen/ltc_params.h $(LTC_OBJS)
	$(CXX) $(CXXFLAGS) $< $(LTC_OBJS) -o $@

build/test_decode: test_decode.cpp ../components/ltc_gen/ltc_core.h $(LTC_OBJS)
	$(CXX) $(CXXFLAGS) $< $(LTC_OBJS) -o $@

build/test_params: test_params.cpp parity_vectors.txt ../components/ltc_gen/ltc_settings.h ../components/ltc_gen/ltc_params.h ../components/ltc_gen/ltc_core.h | build
	$(CXX) $(CXXFLAGS) $< -o $@

# ltc_settings.h PARAMS must list exactly the YAML options of __init__.py
# (pins, sensors and time_id are wiring, not parameters)
test_param_names:
	python3 check_params.py

# the ESPHome schema and ltc_params / ltc_settings give the same results on the
# shared vectors (parity_vectors.txt; test_params runs them through the C++ side)
test_parity:
	python3 check_parity.py

# tools/hwtest.py --simulate on the sample logs (tools/hwtest_samples/)
test_hwtest: | build
	python3 check_hwtest.py

# native firmware: native-only rules and settings-file round trip (firmware/idf/host_test)
build/test_native: ../firmware/idf/host_test/test_native_check.cpp ../firmware/idf/main/native_check.h ../firmware/idf/main/net_settings.h ../components/ltc_gen/ltc_settings.h ../components/ltc_gen/ltc_params.h | build
	$(CXX) $(CXXFLAGS) -I../components/ltc_gen -I../firmware/idf/main $< -o $@

build/test_sim: test_sim.cpp ../components/ltc_gen/ltc_core.h | build
	$(CXX) $(CXXFLAGS) $< -o $@

build/test_audio: test_audio.cpp ../components/ltc_gen/audio_core.h ../components/ltc_gen/ltc_core.h | build
	$(CXX) $(CXXFLAGS) $< -o $@

build/gen_wav: gen_wav.cpp ../components/ltc_gen/ltc_core.h | build
	$(CXX) $(CXXFLAGS) $< -o $@

# ltc_compare.py must recover a known offset (+123 us) and drift (2 ppm fast)
test_compare: build/gen_wav
	./build/gen_wav build/cmp.wav 123 2 300
	python3 ../tools/ltc_compare.py build/cmp.wav --csv build/cmp.csv
	python3 -c "import numpy as n; d=n.loadtxt('build/cmp.csv',delimiter=',',skiprows=1); \
	  s=n.polyfit(d[:,0],d[:,1],1); assert abs(s[1]-123)<25 and abs(s[0]+2)<0.05, s; print('test_compare: passed')"

test: build/test_core build/test_decode build/test_sim build/test_audio build/test_params build/test_native test_compare test_param_names test_parity test_hwtest
	./build/test_core
	./build/test_params
	./build/test_native
	./build/test_decode
	./build/test_sim
	./build/test_audio

clean:
	rm -rf build

.PHONY: all test clean libltc test_compare test_param_names test_parity test_hwtest
