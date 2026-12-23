// RenderView + SDL2 demo: SDL draws a spinning triangle into an area of a miniqt window.
// Linux:  g++ -std=c++11 -O2 sdl_renderview_demo.cpp -o sdl_renderview_demo $(sdl2-config --cflags --libs) -lX11 -pthread
// macOS:  clang++ -std=c++11 -O2 -x objective-c++ sdl_renderview_demo.cpp -o sdl_renderview_demo $(sdl2-config --cflags --libs) -framework Cocoa
// (needs SDL 2.0.18 or newer for SDL_RenderGeometry)
#define MINIQT_NO_DEMO
#include "../miniqt.cpp"
#include <SDL.h>
using namespace mqt;

// The mouse over a RenderView arrives as normal miniqt events (SDL gets none from a window it didn't create)
struct SdlView : public RenderView {
    int mx = -1, my = -1, clicks = 0;
    SdlView() { setMouseTracking(true); }
    void mouseMoveEvent(MouseEvent& e) override { mx = e.x; my = e.y; }
    void mousePressEvent(MouseEvent& e) override { mx = e.x; my = e.y; ++clicks; }
    void leaveEvent() override { mx = my = -1; }
};

int main(int argc, char** argv) {
    Application app(argc, argv);
    if (SDL_Init(SDL_INIT_VIDEO) != 0) { fprintf(stderr, "SDL_Init: %s\n", SDL_GetError()); return 1; }
    Widget win; win.setWindowTitle("miniqt RenderView + SDL demo"); win.resize(520, 440);
    auto* root = new VBoxLayout(8); root->setMargins(10); win.setLayout(root);
    auto* info = new Label("SDL renders into the black area. Move the mouse over it, click to change colours.");
    root->addWidget(info);
    auto* view = new SdlView(); root->addWidget(view, 1);
    auto* row = new HBoxLayout(8); root->addLayout(row);
    auto* pause = new PushButton("Pause");
    auto* status = new Label("waiting for the window...");
    row->addWidget(pause); row->addWidget(status, 1);

    SDL_Window* sw = nullptr;
    SDL_Renderer* sr = nullptr;
    view->nativeCreated.connect([&] {                // the native window exists: hand it to SDL
        sw = SDL_CreateWindowFrom((void*)view->nativeWindow());
        if (!sw) { status->setText(String("SDL_CreateWindowFrom failed: %1").arg(SDL_GetError())); return; }
        sr = SDL_CreateRenderer(sw, -1, 0);
        if (!sr) { status->setText(String("SDL_CreateRenderer failed: %1").arg(SDL_GetError())); return; }
        SDL_RendererInfo ri; SDL_GetRendererInfo(sr, &ri);
        status->setText(String("SDL renderer: %1").arg(ri.name));
    });

    float angle = 0; bool running = true;
    Timer frame;
    frame.timeout.connect([&] {
        SDL_Event ev;                                // SDL's own events (mouse over its area...)
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_QUIT) Application::quit();   // SDL turns Ctrl+C / kill into SDL_QUIT
        }
        if (!sr) return;
        if (running) angle += 0.03f;
        int w = 0, h = 0; SDL_GetRendererOutputSize(sr, &w, &h);
        SDL_SetRenderDrawColor(sr, 16, 20, 28, 255); SDL_RenderClear(sr);
        float cx = w / 2.0f, cy = h / 2.0f, r = (w < h ? w : h) * 0.4f;
        SDL_Vertex v[3];
        SDL_Color col[3] = { {255, 64, 64, 255}, {64, 255, 90, 255}, {80, 115, 255, 255} };
        for (int k = 0; k < view->clicks % 3; ++k) { SDL_Color t = col[0]; col[0] = col[1]; col[1] = col[2]; col[2] = t; }
        for (int i = 0; i < 3; ++i) {
            float a = angle + i * 2.0943951f;
            v[i].position.x = cx + r * SDL_sinf(a); v[i].position.y = cy - r * SDL_cosf(a);
            v[i].color = col[i]; v[i].tex_coord.x = v[i].tex_coord.y = 0;
        }
        SDL_RenderGeometry(sr, nullptr, v, 3, nullptr, 0);
        // the mouse is in widget units; SDL's output can be bigger (Retina = 2x): scale
        int vw = view->width() > 0 ? view->width() : 1, vh = view->height() > 0 ? view->height() : 1;
        int mx = view->mx < 0 ? -1 : view->mx * w / vw, my = view->my < 0 ? -1 : view->my * h / vh;
        if (mx >= 0 && my >= 0) { SDL_Rect m = { mx - 6, my - 6, 12, 12 }; SDL_SetRenderDrawColor(sr, 255, 255, 255, 255); SDL_RenderFillRect(sr, &m); }
        SDL_RenderPresent(sr);
    });
    frame.start(16);
    pause->clicked.connect([&] { running = !running; pause->setText(running ? "Pause" : "Run"); });

    win.show();
    int rc = app.exec();
    if (sr) SDL_DestroyRenderer(sr);                 // SDL first, while the native window still exists
    if (sw) SDL_DestroyWindow(sw);                   // (for a window from SDL_CreateWindowFrom this does not destroy it)
    SDL_Quit();
    return rc;
}
