.PHONY: configure build test asan tsan clean

configure:
	cmake --preset debug

build:
	cmake --build --preset debug

test: build
	ctest --preset debug

asan:
	cmake --preset asan-ubsan && cmake --build --preset asan-ubsan && ctest --preset asan-ubsan

tsan:
	cmake --preset tsan && cmake --build --preset tsan && ctest --preset tsan

clean:
	rm -rf build
