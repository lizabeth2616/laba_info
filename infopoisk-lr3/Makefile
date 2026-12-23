CXX = c++
CXXFLAGS = -std=c++17 -O2

tokenize: tokenize.cpp
	$(CXX) $(CXXFLAGS) -o tokenize tokenize.cpp

test_tokenize: test_tokenize.cpp tokenize.cpp
	$(CXX) $(CXXFLAGS) -o test_tokenize test_tokenize.cpp

test: test_tokenize
	./test_tokenize

clean:
	rm -f tokenize test_tokenize
