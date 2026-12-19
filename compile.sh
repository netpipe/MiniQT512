# Linux (needs libx11-dev / libX11)
g++ -std=c++11 -O2 -Wall miniqt.cpp -o miniqt -lX11

# macOS (compile as Objective-C++; works with or without -fobjc-arc)
clang++ -std=c++11 -O2 -Wall -x objective-c++ miniqt.cpp -o miniqt -framework Cocoa
