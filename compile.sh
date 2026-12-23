# Linux (needs libx11-dev / libX11)
g++ -std=c++11 -O2 -Wall miniqt.cpp -o miniqt -lX11 -pthread

# macOS (compile as Objective-C++; works with or without -fobjc-arc)
clang++ -std=c++11 -O2 -Wall -x objective-c++ miniqt.cpp -o miniqt -framework Cocoa

# With GLWidget (OpenGL): add -DMINIQT_OPENGL and the GL library
#   Linux:  g++ -std=c++11 -O2 -Wall -DMINIQT_OPENGL your_app.cpp -o your_app -lX11 -lGL -pthread
#   macOS:  clang++ -std=c++11 -O2 -Wall -DMINIQT_OPENGL -x objective-c++ your_app.cpp -o your_app -framework Cocoa -framework OpenGL
# RenderView (SDL, video...) needs nothing extra. The examples folder has a GLWidget and an SDL demo.
