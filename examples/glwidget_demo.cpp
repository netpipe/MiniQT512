// GLWidget demo: a spinning OpenGL triangle inside a miniqt window.
// Linux:  g++ -std=c++11 -O2 glwidget_demo.cpp -o glwidget_demo -lX11 -lGL -pthread
// macOS:  clang++ -std=c++11 -O2 -x objective-c++ glwidget_demo.cpp -o glwidget_demo -framework Cocoa -framework OpenGL
#define MINIQT_OPENGL
#define MINIQT_NO_DEMO
#include "../miniqt.cpp"
using namespace mqt;

class Triangle : public GLWidget {
public:
    float angle = 0, speed = 2;
protected:
    void initializeGL() override { glClearColor(0.10f, 0.12f, 0.16f, 1.0f); }
    void resizeGL(int w, int h) override {
        glViewport(0, 0, w, h);
        glMatrixMode(GL_PROJECTION); glLoadIdentity();
        double a = h > 0 ? (double)w / h : 1.0;                  // keep the triangle's shape on any size
        glOrtho(-a, a, -1, 1, -1, 1);
    }
    void paintGL() override {
        glClear(GL_COLOR_BUFFER_BIT);
        glMatrixMode(GL_MODELVIEW); glLoadIdentity();
        glRotatef(angle, 0, 0, 1);
        glBegin(GL_TRIANGLES);
        glColor3f(1.0f, 0.25f, 0.25f); glVertex2f(0.0f, 0.8f);
        glColor3f(0.25f, 1.0f, 0.35f); glVertex2f(-0.7f, -0.45f);
        glColor3f(0.30f, 0.45f, 1.0f); glVertex2f(0.7f, -0.45f);
        glEnd();
    }
};

int main(int argc, char** argv) {
    Application app(argc, argv);
    Widget win; win.setWindowTitle("miniqt GLWidget demo"); win.resize(520, 440);
    auto* root = new VBoxLayout(8); root->setMargins(10); win.setLayout(root);
    root->addWidget(new Label("OpenGL in a miniqt window (GLWidget: initializeGL / resizeGL / paintGL)"));
    auto* gl = new Triangle(); root->addWidget(gl, 1);
    auto* row = new HBoxLayout(8); root->addLayout(row);
    auto* pause = new PushButton("Pause");
    auto* speed = new Slider(); speed->setRange(0, 10); speed->setValue(2);
    auto* fps = new Label("0 fps");
    row->addWidget(pause); row->addWidget(new Label("Speed")); row->addWidget(speed, 1); row->addWidget(fps);

    Timer anim;                                     // ~60 frames a second
    anim.timeout.connect([&] { gl->angle += gl->speed; gl->update(); });
    anim.start(16);
    pause->clicked.connect([&] {
        if (anim.isActive()) { anim.stop(); pause->setText("Run"); } else { anim.start(16); pause->setText("Pause"); }
    });
    speed->valueChanged.connect([&](int v) { gl->speed = (float)v; });
    ElapsedTimer clock; clock.start(); int lastFrames = 0;
    Timer fpsTimer;
    fpsTimer.timeout.connect([&] {
        long long ms = clock.restart();
        int f = gl->frameCount();
        fps->setText(String("%1 fps").arg(ms > 0 ? (int)((f - lastFrames) * 1000 / ms) : 0));
        lastFrames = f;
    });
    fpsTimer.start(1000);
    win.show();
    return app.exec();
}
