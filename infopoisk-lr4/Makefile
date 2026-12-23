CXX = c++
CXXFLAGS = -std=c++17 -O2

stem: stem.cpp
	$(CXX) $(CXXFLAGS) -o stem stem.cpp

test_stem: test_stem.cpp stem.cpp
	$(CXX) $(CXXFLAGS) -o test_stem test_stem.cpp

test: test_stem
	./test_stem

clean:
	rm -f stem test_stem
