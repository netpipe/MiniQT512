/* miniqt.cpp — a single-file, Qt 5.12-flavoured micro GUI framework.
 *
 *   Linux : g++     -std=c++11 -O2 miniqt.cpp -o miniqt -lX11
 *   macOS : clang++ -std=c++11 -O2 -x objective-c++ miniqt.cpp -o miniqt -framework Cocoa
 *
 * Contents: String/StringList, Signal/slots, Application loop, Timer,
 * Widget tree + Painter, H/VBoxLayout, Label, PushButton, CheckBox,
 * RadioButton, LineEdit, Slider, ProgressBar, MessageBox.
 * No networking / webengine / multimedia / threads — on purpose.
 */

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <cmath>
#include <ctime>
#include <string>
#include <vector>
#include <map>
#include <functional>
#include <algorithm>
#include <chrono>
#include <thread>
#include <mutex>
#include <atomic>
#include <memory>
#include <climits>
#include <deque>

#ifdef __APPLE__
#  ifndef __OBJC__
#    error "macOS: compile as Objective-C++:  clang++ -x objective-c++ miniqt.cpp -framework Cocoa"
#  endif
#  import <Cocoa/Cocoa.h>
#  ifdef MINIQT_OPENGL
#    define GL_SILENCE_DEPRECATION
#    import <OpenGL/gl.h>
#  endif
#else
#  include <X11/Xlib.h>
#  include <X11/Xutil.h>
#  include <X11/Xatom.h>
#  include <fcntl.h>
#  include <X11/keysym.h>
#  ifdef MINIQT_OPENGL
#    include <GL/gl.h>
#    include <GL/glx.h>
#  endif
#  include <locale.h>
#  include <sys/select.h>
#  include <sys/time.h>
#  include <unistd.h>
#  ifdef X_HAVE_UTF8_STRING
#    define MQT_DrawStr  Xutf8DrawString
#    define MQT_Extents  Xutf8TextExtents
#  else
#    define MQT_DrawStr  XmbDrawString
#    define MQT_Extents  XmbTextExtents
#  endif
#endif

namespace mqt {

/* ================= 1. basic value types ================= */

struct Color {
    uint8_t r, g, b, a;
    Color() : r(0), g(0), b(0), a(255) {}
    Color(int rr, int gg, int bb, int aa = 255)
        : r((uint8_t)rr), g((uint8_t)gg), b((uint8_t)bb), a((uint8_t)aa) {}
    uint32_t rgb() const { return ((uint32_t)r << 16) | ((uint32_t)g << 8) | b; }
    bool operator==(const Color& o) const { return r == o.r && g == o.g && b == o.b; }
    bool operator!=(const Color& o) const { return !(*this == o); }
};

struct Rect {
    int x, y, w, h;
    Rect() : x(0), y(0), w(0), h(0) {}
    Rect(int x_, int y_, int w_, int h_) : x(x_), y(y_), w(w_), h(h_) {}
    int left()   const { return x; }
    int top()    const { return y; }
    int right()  const { return x + w - 1; }
    int bottom() const { return y + h - 1; }
    bool isEmpty()   const { return w <= 0 || h <= 0; }
    bool contains(int px, int py) const { return px >= x && py >= y && px < x + w && py < y + h; }
    Rect translated(int dx, int dy) const { return Rect(x + dx, y + dy, w, h); }
    Rect adjusted(int l, int t, int r, int b) const { return Rect(x + l, y + t, w + r - l, h + b - t); }
    Rect united(const Rect& o) const {
        if (isEmpty()) return o;
        if (o.isEmpty()) return *this;
        int nx = std::min(x, o.x), ny = std::min(y, o.y);
        int nr = std::max(right(), o.right()), nb = std::max(bottom(), o.bottom());
        return Rect(nx, ny, nr - nx + 1, nb - ny + 1);
    }
    Rect intersected(const Rect& o) const {
        int nx = std::max(x, o.x), ny = std::max(y, o.y);
        int nr = std::min(right(), o.right()), nb = std::min(bottom(), o.bottom());
        return (nr < nx || nb < ny) ? Rect() : Rect(nx, ny, nr - nx + 1, nb - ny + 1);
    }
};

struct Size {
    int w, h;
    Size() : w(0), h(0) {}
    Size(int w_, int h_) : w(w_), h(h_) {}
};

struct Point { int x, y; };

enum Key : int {
    Key_Unknown = 0, Key_Left, Key_Right, Key_Up, Key_Down,
    Key_Home, Key_End, Key_Backspace, Key_Delete,
    Key_Enter, Key_Tab, Key_Escape, Key_PageUp, Key_PageDown
};

struct KeyEvent {
    Key key = Key_Unknown;
    uint32_t ch = 0;     // unicode char if printable (with ctrl: the letter, e.g. 'c' for Ctrl+C)
    bool shift = false;
    bool ctrl = false;   // Ctrl on Linux, Cmd (or Ctrl) on macOS
};

struct MouseEvent {
    int x = 0, y = 0;    // widget-local
    int button = 0;      // 1 left, 2 middle, 3 right
    int clicks = 1;      // 2 = the second click of a double-click
};

struct WheelEvent {
    int x = 0, y = 0;    // widget-local
    int dx = 0, dy = 0;  // in notches: dy > 0 = scroll up (away from the user), dx > 0 = scroll left
    bool shift = false;
};

enum Alignment {
    AlignLeft = 0, AlignHCenter = 1, AlignRight = 2,
    AlignTop = 0, AlignVCenter = 4, AlignBottom = 8
};

/* ================= 2. String / StringList (QString-ish, UTF-8) ================= */

class StringList;   // defined right after String (a vector needs the complete element type)

class String {
    std::string s_;

    static int cpLen(unsigned char c) {
        return c < 0x80 ? 1 : (c < 0xC0 ? 1 : (c < 0xE0 ? 2 : (c < 0xF0 ? 3 : 4)));
    }
    static uint32_t cpAt(const std::string& s, size_t i) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x80) return c;
        if (c < 0xC0) return 0xFFFD;
        uint32_t cp; int extra;
        if (c < 0xE0) { cp = c & 0x1F; extra = 1; }
        else if (c < 0xF0) { cp = c & 0x0F; extra = 2; }
        else { cp = c & 0x07; extra = 3; }
        for (int k = 0; k < extra && i + 1 + k < s.size(); ++k) {
            unsigned char cc = (unsigned char)s[i + 1 + k];
            if ((cc & 0xC0) != 0x80) break;
            cp = (cp << 6) | (cc & 0x3F);
        }
        return cp;
    }
    size_t bytePos(int cpIndex) const {
        size_t i = 0;
        for (int k = 0; k < cpIndex && i < s_.size(); ++k) i += cpLen((unsigned char)s_[i]);
        return i;
    }

public:
    String() {}
    String(const char* c) : s_(c ? c : "") {}
    String(const std::string& s) : s_(s) {}
    String(char c) : s_(1, c) {}

    static String fromCodepoint(uint32_t cp) {
        String out;
        if (cp < 0x80) { out.s_ += (char)cp; return out; }
        int n = cp < 0x800 ? 2 : (cp < 0x10000 ? 3 : 4);
        unsigned char lead = n == 2 ? 0xC0 : (n == 3 ? 0xE0 : 0xF0);
        char buf[4];
        buf[n - 1] = 0;
        uint32_t v = cp;
        for (int i = n - 1; i >= 1; --i) { buf[i] = (char)(0x80 | (v & 0x3F)); v >>= 6; }
        buf[0] = (char)(lead | v);
        out.s_.assign(buf, n);
        return out;
    }

    bool isEmpty() const { return s_.empty(); }
    int length() const {                       // code points
        int n = 0;
        for (size_t i = 0; i < s_.size(); i += cpLen((unsigned char)s_[i])) ++n;
        return n;
    }
    int byteSize() const { return (int)s_.size(); }
    const char* c_str() const { return s_.c_str(); }
    const std::string& toStdString() const { return s_; }

    String& append(const String& o) { s_ += o.s_; return *this; }
    String& append(char c) { s_ += c; return *this; }
    String& operator+=(const String& o) { return append(o); }
    String operator+(const String& o) const { String t(*this); t.append(o); return t; }
    friend String operator+(const char* a, const String& b) { return String(a) + b; }
    bool operator==(const String& o) const { return s_ == o.s_; }
    bool operator!=(const String& o) const { return s_ != o.s_; }
    bool operator<(const String& o) const { return s_ < o.s_; }

    uint32_t charAt(int i) const {
        if (i < 0) return 0;
        size_t p = bytePos(i);
        return p < s_.size() ? cpAt(s_, p) : 0;
    }
    String mid(int pos, int len = -1) const {
        int n = length();
        if (pos < 0) pos = 0;
        if (pos >= n) return String();
        if (len < 0 || pos + len > n) len = n - pos;
        size_t b0 = bytePos(pos), b1 = bytePos(pos + len);
        return String(s_.substr(b0, b1 - b0));
    }
    String left(int n) const { return mid(0, n); }
    String right(int n) const {
        int L = length();
        return n >= L ? *this : mid(L - n);
    }
    String trimmed() const {
        const char* ws = " \t\r\n";
        size_t b = s_.find_first_not_of(ws), e = s_.find_last_not_of(ws);
        return b == std::string::npos ? String() : String(s_.substr(b, e - b + 1));
    }
    String toUpper() const {
        String t(*this);
        for (auto& c : t.s_) if (c >= 'a' && c <= 'z') c = (char)(c - 32);
        return t;
    }
    String toLower() const {
        String t(*this);
        for (auto& c : t.s_) if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
        return t;
    }
    int indexOf(const String& sub, int from = 0, bool ci = false) const {
        int n = length(), m = sub.length();
        if (m == 0) return from <= n ? from : -1;
        String hay = ci ? toUpper() : *this;
        String nd = ci ? sub.toUpper() : sub;
        size_t bp = hay.bytePos(from);
        for (int i = from; i + m <= n; ++i) {
            if (hay.s_.compare(bp, nd.s_.size(), nd.s_) == 0) return i;
            if (bp < hay.s_.size()) bp += cpLen((unsigned char)hay.s_[bp]);
        }
        return -1;
    }
    int lastIndexOf(const String& sub, bool ci = false) const {
        int n = length(), m = sub.length(), best = -1;
        for (int i = 0; i + m <= n; ++i)
            if (mid(i, m).compare(sub, ci) == 0) best = i;
        return best;
    }
    bool contains(const String& sub, bool ci = false) const { return indexOf(sub, 0, ci) >= 0; }
    bool startsWith(const String& sub, bool ci = false) const { return indexOf(sub, 0, ci) == 0; }
    bool endsWith(const String& sub, bool ci = false) const {
        int i = lastIndexOf(sub, ci);
        return i >= 0 && i + sub.length() == length();
    }
    int compare(const String& o, bool ci = false) const {
        String a = ci ? toUpper() : *this, b = ci ? o.toUpper() : o;
        return a.s_ < b.s_ ? -1 : (a.s_ == b.s_ ? 0 : 1);
    }
    String& replace(const String& before, const String& after) {
        if (before.isEmpty()) return *this;
        String out; int i = 0;
        for (;;) {
            int j = indexOf(before, i);
            if (j < 0) { out.append(mid(i)); break; }
            out.append(mid(i, j - i));
            out.append(after);
            i = j + before.length();
        }
        s_ = out.s_;
        return *this;
    }
    StringList split(const String& sep, bool keepEmpty = false) const;
    String repeated(int n) const {
        String out;
        for (int i = 0; i < n; ++i) out.append(*this);
        return out;
    }
    String reversed() const {
        String out; int n = length();
        for (int i = n - 1; i >= 0; --i) out.append(fromCodepoint(charAt(i)));
        return out;
    }
    String arg(const String& a) const {   // replaces lowest %1..%9
        for (char d = '1'; d <= '9'; ++d) {
            String ph = String("%") + d;
            int i = indexOf(ph);
            if (i >= 0) return mid(0, i) + a + mid(i + 2);
        }
        return *this;
    }
    String arg(int v) const { return arg(number(v)); }
    String arg(double v, int prec = 2) const { return arg(number(v, prec)); }

    int toInt(bool* ok = nullptr) const {
        char* end = nullptr;
        long v = strtol(s_.c_str(), &end, 10);
        if (ok) *ok = end && *end == 0 && !s_.empty();
        return (int)v;
    }
    double toDouble(bool* ok = nullptr) const {
        char* end = nullptr;
        double v = strtod(s_.c_str(), &end);
        if (ok) *ok = end && *end == 0 && !s_.empty();
        return v;
    }
    static String number(long long v) {
        char buf[32]; snprintf(buf, sizeof buf, "%lld", v);
        return String(buf);
    }
    static String number(int v) { return number((long long)v); }
    static String number(double v, int prec = 2) {
        char fmt[16], buf[64];
        snprintf(fmt, sizeof fmt, "%%.%df", prec);
        snprintf(buf, sizeof buf, fmt, v);
        return String(buf);
    }
};

class StringList : public std::vector<String> {
public:
    StringList() {}
    StringList(std::initializer_list<String> il) : std::vector<String>(il) {}
    void append(const String& s) { push_back(s); }
    StringList& operator<<(const String& s) { push_back(s); return *this; }
    int count() const { return (int)size(); }
    bool contains(const String& s) const { return std::find(begin(), end(), s) != end(); }
    String join(const String& sep) const;
};

inline StringList String::split(const String& sep, bool keepEmpty) const {
    StringList out;
    if (sep.isEmpty()) { out.append(*this); return out; }
    int i = 0;
    for (;;) {
        int j = indexOf(sep, i);
        if (j < 0) {
            String tail = mid(i);
            if (keepEmpty || !tail.isEmpty()) out.append(tail);
            break;
        }
        String part = mid(i, j - i);
        if (keepEmpty || !part.isEmpty()) out.append(part);
        i = j + sep.length();
    }
    return out;
}

inline String StringList::join(const String& sep) const {
    String out;
    for (size_t i = 0; i < size(); ++i) {
        if (i) out.append(sep);
        out.append(at(i));
    }
    return out;
}

/* ================= 3. signals & slots ================= */

template <typename... Args>
class Signal {
public:
    typedef std::function<void(Args...)> Slot;
    int connect(Slot f) { conns_.push_back({ nextId_, std::move(f) }); return nextId_++; }
    void disconnect(int id) {
        for (size_t i = 0; i < conns_.size(); ++i)
            if (conns_[i].id == id) { conns_.erase(conns_.begin() + i); return; }
    }
    void emit(Args... a) const {           // copy: safe against reconnect in slot
        auto copy = conns_;
        for (auto& c : copy) c.f(a...);
    }
    void operator()(Args... a) const { emit(a...); }
    bool isEmpty() const { return conns_.empty(); }
private:
    struct Conn { int id; Slot f; };
    std::vector<Conn> conns_;
    int nextId_ = 1;
};

// Qt-style free connect:  connect(btn, &PushButton::clicked, []{ ... });
template <class Sender, class... Args, class F>
int connect(Sender* sender, Signal<Args...> Sender::* member, F&& f) {
    return (sender->*member).connect(std::forward<F>(f));
}

/* ================= 4. time helpers ================= */

typedef std::chrono::steady_clock Clock;
inline long long nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        Clock::now().time_since_epoch()).count();
}

/* ================= 5. forward declarations ================= */

class Painter;
class Widget;
class Application;
class Layout;

void platformShow(Widget* w);
void platformHide(Widget* w);
void platformClose(Widget* w);
void platformRepaint(Widget* w);
void platformSetTitle(Widget* w);        // only if the native window already exists
void platformResizeWindow(Widget* w);    // only if the native window already exists
Size platformMeasure(const String& s, int fontPx);
void platformWake();                     // wakes the event loop (from any thread)
void platformSetClipboard(const String& s);
String platformGetClipboard();
/* native child windows inside a window (RenderView / GLWidget). kind 0 = plain, 1 = OpenGL */
void* platformChildCreate(Widget* top, int kind, void* owner);
void platformChildPlace(void* child, const Rect& r, bool visible);
void platformChildDestroy(void* child);
bool platformChildDead(void* child);              // its window was closed (the OS destroyed it with it)
uintptr_t platformChildHandle(void* child);       // X11 Window / NSView*
Size platformChildPixelSize(void* child, const Size& s);
bool platformGLMakeCurrent(void* child);
void platformGLDoneCurrent(void* child);
void platformGLSwap(void* child);
void* platformGLSaveCurrent();                    // whatever GL context is current now (SDL's...)
void platformGLRestoreCurrent(void* saved);       // ...made current again (and the saved record freed)
void mqSyncNativeChildren(Widget* top);
void mqChildExposed(void* owner);
int  platformFontHeight(int fontPx);

/* ================= 6. theme ================= */

struct Theme {
    Color window       {240, 240, 240};
    Color panel        {255, 255, 255};
    Color button       {228, 228, 228};
    Color buttonHover  {236, 236, 236};
    Color buttonDown   {206, 206, 206};
    Color border       {140, 140, 140};
    Color text         { 30,  30,  30};
    Color disabledText {150, 150, 150};
    Color accent       { 47, 118, 224};
    Color editBg       {255, 255, 255};
    Color placeholder  {160, 160, 160};
    Color track        {200, 200, 200};
    Color knob         {250, 250, 250};
    int fontPx = 13;
};

inline Theme* theme() { static Theme t; return &t; }

/* ================= 7. Painter ================= */

class Painter {
public:
    void save() { stack_.push_back({ ox_, oy_ }); }
    void restore() { if (!stack_.empty()) { ox_ = stack_.back().ox; oy_ = stack_.back().oy; stack_.pop_back(); } }
    void translate(int dx, int dy) { ox_ += dx; oy_ += dy; }
    int fontHeight() { return platformFontHeight(fontSize_); }
    Size measure(const String& s) { return platformMeasure(s, fontSize_); }

    void setPen(const Color& c) { pen_ = c; hasPen_ = true; }
    void setNoPen() { hasPen_ = false; }
    void setBrush(const Color& c) { brush_ = c; }
    void setFontSize(int px) { fontSize_ = px; }

    void pushClip(const Rect& r);
    void popClip();

    void fillRect(int x, int y, int w, int h);
    void fillRect(const Rect& r) { fillRect(r.x, r.y, r.w, r.h); }
    void fillRect(const Rect& r, const Color& c) { setBrush(c); fillRect(r.x, r.y, r.w, r.h); }
    void drawRect(int x, int y, int w, int h);
    void drawRect(const Rect& r) { drawRect(r.x, r.y, r.w, r.h); }
    void drawLine(int x1, int y1, int x2, int y2);
    void fillEllipse(int x, int y, int w, int h);
    void fillRoundedRect(const Rect& r, int radius);
    void drawText(int x, int y, const String& s);
    void drawText(const Rect& r, int flags, const String& s) {
        Size sz = measure(s);
        int tx = r.x + ((flags & AlignHCenter) ? (r.w - sz.w) / 2
                    : (flags & AlignRight) ? r.w - sz.w : 0);
        int ty = r.y + ((flags & AlignVCenter) ? (r.h - sz.h) / 2
                    : (flags & AlignBottom) ? r.h - sz.h : 0);
        drawText(tx, ty, s);
    }

private:
    struct State { int ox, oy; };
    std::vector<State> stack_;
    std::vector<Rect> clips_;          // absolute
    int ox_ = 0, oy_ = 0;
    Color pen_{0, 0, 0}, brush_{0, 0, 0};
    bool hasPen_ = true;
    int fontSize_ = 13;
#ifdef __APPLE__
public:
    // set by the Cocoa view (an Objective-C class can't be a C++ friend)
    void setContext(CGContextRef c) { ctx_ = c; }
private:
    CGContextRef ctx_ = nullptr;
#else
    Display* dpy_ = nullptr;
    Drawable drw_ = 0;
    GC gc_ = 0;
    void applyClip();
public:
    void setTarget(Display* d, Drawable drw, GC gc) { dpy_ = d; drw_ = drw; gc_ = gc; }   // X11 backend
private:
#endif
};

/* ================= 8. Widget base ================= */

class Widget {
public:
    explicit Widget(Widget* parent = nullptr) { if (parent) parent->addChild(this); }

    virtual ~Widget();                // defined after Application / Layout (needs both complete)

    /* --- geometry --- */
    int x() const { return x_; } int y() const { return y_; }
    int width() const { return w_; } int height() const { return h_; }
    Rect rect() const { return Rect(0, 0, w_, h_); }
    Rect geometry() const { return Rect(x_, y_, w_, h_); }
    void setGeometry(int x, int y, int w, int h) { move(x, y); resize(w, h); }
    void setGeometry(const Rect& r) { setGeometry(r.x, r.y, r.w, r.h); }
    void move(int x, int y) { x_ = x; y_ = y; }
    void resize(int w, int h) {
        w = std::max(minW_, std::min(maxW_, std::max(0, w)));
        h = std::max(minH_, std::min(maxH_, std::max(0, h)));
        if (w == w_ && h == h_) return;
        w_ = w; h_ = h;
        if (isWindow() && native_) platformResizeWindow(this);
        relayout();
        resizeEvent();
        update();
    }
    void setFixedSize(int w, int h) { minW_ = maxW_ = w; minH_ = maxH_ = h; resize(w, h); }
    void setMinimumSize(int w, int h) { minW_ = w; minH_ = h; resize(w_, h_); }
    void setMaximumSize(int w, int h) { maxW_ = w; maxH_ = h; resize(w_, h_); }
    Size minimumSize() const { return Size(minW_, minH_); }
    void relayout();                  // defined after Layout

    Point posInWindow() const {
        int ax = 0, ay = 0;
        for (const Widget* w = this; w && w->parent_; w = w->parent_) { ax += w->x_; ay += w->y_; }
        return Point{ ax, ay };
    }
    Widget* topLevel() {
        Widget* w = this;
        while (w->parent_) w = w->parent_;
        return w;
    }

    /* --- state ---
       Windows are visible once show() is called. Child widgets are visible by default (like Qt:
       a child shows with its window) unless hide() was called on it or on a parent. */
    bool isVisible() const {
        for (const Widget* w = this; w; w = w->parent_) {
            if (w->parent_ == nullptr) return w->shown_;
            if (w->hidden_) return false;
        }
        return false;
    }
    bool isHidden() const { return parent_ ? hidden_ : !shown_; }
    bool isEnabled() const {
        for (const Widget* w = this; w; w = w->parent_) if (!w->enabled_) return false;
        return true;
    }
    void setEnabled(bool e) { enabled_ = e; update(); }
    bool hasFocus() const;
    bool isFocusable() const { return focusable_; }
    void setFocusable(bool f) { focusable_ = f; }
    void setFocus();
    bool isWindow() const { return parent_ == nullptr; }

    /* --- tree --- */
    Widget* parentWidget() const { return parent_; }
    const std::vector<Widget*>& children() const { return children_; }
    // returns false (and changes nothing) for null, itself, or one of its own ancestors (would make a cycle)
    bool addChild(Widget* c) {
        if (!c || c == this) return false;
        for (const Widget* a = parent_; a; a = a->parent_) if (a == c) return false;
        if (c->parent_ == this) return true;
        if (c->parent_) c->parent_->removeChild(c);
        c->parent_ = this;
        children_.push_back(c);
        return true;
    }
    void removeChild(Widget* c) {
        auto it = std::find(children_.begin(), children_.end(), c);
        if (it != children_.end()) { children_.erase(it); c->parent_ = nullptr; }
    }
    Widget* childAt(int x, int y, Point* localOut = nullptr) {
        for (auto it = children_.rbegin(); it != children_.rend(); ++it) {
            Widget* c = *it;
            if (c->hidden_ || !c->isEnabled()) continue;
            if (x >= c->x_ && y >= c->y_ && x < c->x_ + c->w_ && y < c->y_ + c->h_) {
                Point sub;
                Widget* deep = c->childAt(x - c->x_, y - c->y_, &sub);
                if (deep) { if (localOut) *localOut = sub; return deep; }
                if (localOut) { localOut->x = x - c->x_; localOut->y = y - c->y_; }
                return c;
            }
        }
        return nullptr;
    }

    /* --- layout --- */
    bool setLayout(Layout* l);
    Layout* layout() const { return layout_; }

    /* --- window-ness --- */
    void setWindowTitle(const String& t) { title_ = t; if (isWindow() && native_) platformSetTitle(this); }
    String windowTitle() const { return title_; }
    void show() {
        if (isWindow()) { shown_ = true; platformShow(this); update(); }
        else { hidden_ = false; if (parent_) { parent_->relayout(); parent_->update(); } }
    }
    void hide() {
        if (isWindow()) {
            if (!shown_) return;
            shown_ = false;
            platformHide(this);
        } else {
            if (hidden_) return;
            hidden_ = true;
            if (parent_) parent_->update();
        }
    }
    void setVisible(bool v) { if (v) show(); else hide(); }
    // call when sizeHint() changes (new text...): the parent's layout gives it the new size (Qt: updateGeometry)
    void updateGeometry() { if (parent_) parent_->relayout(); update(); }
    void close();
    void update();                    // defined after Application

    /* --- native handle (used by the platform backends) --- */
    void* nativeHandle() const { return native_; }
    void setNativeHandle(void* h) { native_ = h; }

    /* --- events (subclasses override) --- */
    virtual Size sizeHint() const;    // a widget with a layout: the layout's size; else 100 x 24
    virtual void paintEvent(Painter& p) {
        if (isWindow()) { p.fillRect(rect(), theme()->window); }
    }
    virtual void mousePressEvent(MouseEvent&) {}
    virtual void mouseMoveEvent(MouseEvent&) {}
    virtual void mouseReleaseEvent(MouseEvent&) {}
    virtual void keyPressEvent(KeyEvent&) {}
    virtual void focusInEvent() {}
    virtual void focusOutEvent() {}
    virtual void enterEvent() {}
    virtual void leaveEvent() {}
    virtual void resizeEvent() {}
    // mouse wheel: return true when used, otherwise it goes on to the parent (like Qt's event->ignore())
    virtual bool wheelEvent(WheelEvent&) { return false; }
    // the area a layout set on this widget fills (a GroupBox keeps room for its title)
    virtual Rect contentsRect() const { return rect(); }
    // also get mouseMoveEvent while no button is held (menus, hover lists)
    void setMouseTracking(bool on) { tracking_ = on; }
    bool hasMouseTracking() const { return tracking_; }

    void paintTree(Painter& p) {
        if (isWindow() ? !shown_ : hidden_) return;
        p.save();
        p.translate(x_, y_);
        p.pushClip(rect());
        paintEvent(p);
        for (auto c : children_) c->paintTree(p);
        p.popClip();
        p.restore();
    }

    Signal<> destroyed;
    Signal<> closed;                 // top-level windows

    String name;                     // objectName

private:
    friend class Application;
    friend class Layout;
    Widget* parent_ = nullptr;
    std::vector<Widget*> children_;
    Layout* layout_ = nullptr;
    int x_ = 0, y_ = 0, w_ = 200, h_ = 150;
    int minW_ = 0, minH_ = 0, maxW_ = 100000, maxH_ = 100000;
    bool shown_ = false;             // top-level: show() was called
    bool hidden_ = false;            // child: hide() was called
    bool enabled_ = true, focusable_ = false, tracking_ = false;
    String title_;
    void* native_ = nullptr;         // platform handle (X11 window / NSWindow)
};

/* ================= 9. layouts ================= */

class Layout {
public:
    explicit Layout(int spacing = 6) : spacing_(spacing) {}
    virtual ~Layout();                             // defined after Widget (detaches from its owner)
    Layout* parentLayout() const { return parentLayout_; }
    bool isInstalled() const { return parentLayout_ || installedOn_; }   // already owned somewhere
    void setMargins(int m) { margin_ = m; reapply(); }
    void setContentsMargins(int m) { setMargins(m); }
    void setSpacing(int s) { spacing_ = s; reapply(); }
    static int clampStretch(int s) { return s < 0 ? 0 : (s > 1000000 ? 1000000 : s); }   // negative = 0
    bool addWidget(Widget* w, int stretch = 0) {
        if (!w) return false;
        for (const Item& it : items_) if (it.w == w) return false;           // already in this layout
        items_.push_back(Item());
        items_.back().w = w;
        items_.back().stretch = clampStretch(stretch);
        if (owner_) { owner_->addChild(w); reapply(); }
        return true;
    }
    // A layout has exactly one owner. Refused (returns false, nothing changes): null, itself, a layout that
    // already belongs to another layout or widget, or one of our own parents (a cycle). Before, adding the
    // same layout twice or to two parents made both delete it = double free.
    bool addLayout(Layout* l, int stretch = 0) {
        if (!l || l == this || l->isInstalled()) return false;
        for (const Layout* a = parentLayout_; a; a = a->parentLayout_) if (a == l) return false;
        items_.push_back(Item());
        items_.back().layout = l;
        items_.back().stretch = clampStretch(stretch);
        l->parentLayout_ = this;
        // the nested layout may already hold widgets: they become children of our owner too
        // (before: widgets added to a row BEFORE the row was added were never parented = invisible)
        l->setOwner(owner_);
        reapply();
        return true;
    }
    void addStretch(int stretch = 1) {
        items_.push_back(Item());
        items_.back().spacer = true;
        items_.back().stretch = clampStretch(stretch);
        reapply();
    }
    void addSpacing(int px) {
        items_.push_back(Item());
        items_.back().spacer = true;
        items_.back().fixed = px;
        reapply();
    }
    // takes a nested layout back out (the caller owns it again); also searches nested layouts
    bool removeLayout(Layout* l) {
        for (size_t i = 0; i < items_.size(); ++i) {
            if (items_[i].layout == l) { l->parentLayout_ = nullptr; l->owner_ = nullptr; items_.erase(items_.begin() + i); reapply(); return true; }
            if (items_[i].layout && items_[i].layout->removeLayout(l)) return true;
        }
        return false;
    }
    bool removeWidget(Widget* w) {     // also searches nested layouts
        for (size_t i = 0; i < items_.size(); ++i) {
            if (items_[i].w == w) { items_.erase(items_.begin() + i); reapply(); return true; }
            if (items_[i].layout && items_[i].layout->removeWidget(w)) return true;
        }
        return false;
    }
    int count() const { return (int)items_.size(); }
    virtual void apply(const Rect& area) = 0;
    virtual bool horizontal() const = 0;
    virtual Size sizeHint() const {
        bool h = horizontal();
        int along = 2 * margin_, cross = 0, n = 0;
        for (auto& it : items_) {
            if (it.w && it.w->isHidden()) continue;
            if (n++) along += spacing_;
            along += hintAlong(it, h);
            cross = std::max(cross, hintAlong(it, !h));
        }
        cross += 2 * margin_;
        return h ? Size(along, cross) : Size(cross, along);
    }

protected:
    struct Item { Widget* w = nullptr; Layout* layout = nullptr; int stretch = 0; bool spacer = false; int fixed = 0; };
    int hintAlong(const Item& it, bool horiz) const {
        if (it.spacer) return it.fixed;
        if (it.w) { Size s = it.w->sizeHint(), m = it.w->minimumSize();
                    return horiz ? std::max(s.w, m.w) : std::max(s.h, m.h); }
        if (it.layout) { Size s = it.layout->sizeHint(); return horiz ? s.w : s.h; }
        return 0;
    }
    void setOwner(Widget* o) {
        owner_ = o;
        if (!o) return;
        for (auto& it : items_) {
            if (it.w) o->addChild(it.w);
            else if (it.layout) it.layout->setOwner(o);
        }
    }
    void distribute(const Rect& area, bool horiz) {
        Rect a = area.adjusted(margin_, margin_, -margin_, -margin_);
        std::vector<Item*> vis;
        for (auto& it : items_) if (!(it.w && it.w->isHidden())) vis.push_back(&it);
        int n = (int)vis.size();
        if (n <= 0 || a.w <= 0 || a.h <= 0) return;
        // 64-bit totals: no overflow however many items or how big their hints / stretch factors
        long long avail = (long long)(horiz ? a.w : a.h) - (long long)spacing_ * (n - 1);
        long long totalHint = 0, totalStretch = 0;
        for (auto* it : vis) { totalHint += std::max(0, hintAlong(*it, horiz)); totalStretch += it->stretch; }
        // extra space goes to the items with a stretch factor; with none, items keep their natural
        // size (like Qt's fixed-height buttons/labels) and the free space stays at the end.
        // If space is short, everything shrinks proportionally to its natural size.
        const long long extra = avail - totalHint;
        long long given = 0, stretchSeen = 0;
        int pos = horiz ? a.x : a.y;
        for (int i = 0; i < n; ++i) {
            Item& it = *vis[i];
            long long sz = std::max(0, hintAlong(it, horiz));
            if (extra > 0 && totalStretch > 0 && it.stretch > 0) {
                // stretches are 0..1e6 and stretchSeen <= totalStretch, so the share is 0..extra (fits int)
                stretchSeen += it.stretch;
                const long long share = extra * stretchSeen / totalStretch - given;   // no rounding loss
                given += share;
                sz += share;
            } else if (extra < 0 && totalHint > 0) {
                sz += extra * sz / totalHint;                // shrink in proportion, never below 0
            }
            if (sz < 0) sz = 0;
            if (sz > 1000000) sz = 1000000;
            int cross = horiz ? a.h : a.w;
            Rect sub = horiz ? Rect(pos, a.y, (int)sz, cross) : Rect(a.x, pos, cross, (int)sz);
            if (it.w) it.w->setGeometry(sub);
            else if (it.layout) it.layout->apply(sub);
            pos += (int)sz + spacing_;
        }
    }
    void reapply() { if (owner_) owner_->relayout(); }

    std::vector<Item> items_;
    int spacing_ = 6, margin_ = 8;
    Widget* owner_ = nullptr;          // the widget whose children our widgets are
    Layout* parentLayout_ = nullptr;   // the layout we are nested in (it deletes us)
    Widget* installedOn_ = nullptr;    // the widget we are set on with setLayout() (it deletes us)
    friend class Widget;
};

class HBoxLayout : public Layout {
public:
    explicit HBoxLayout(int spacing = 6) : Layout(spacing) {}
    void apply(const Rect& area) override { distribute(area, true); }
    bool horizontal() const override { return true; }
};

class VBoxLayout : public Layout {
public:
    explicit VBoxLayout(int spacing = 6) : Layout(spacing) {}
    void apply(const Rect& area) override { distribute(area, false); }
    bool horizontal() const override { return false; }
};

// Refused (returns false) for a layout that already belongs to another widget or layout.
inline bool Widget::setLayout(Layout* l) {
    if (l == layout_) return true;
    if (l && l->isInstalled()) return false;
    Layout* old = layout_;
    layout_ = nullptr;
    if (old) { old->installedOn_ = nullptr; delete old; }
    layout_ = l;
    if (l) { l->installedOn_ = this; l->setOwner(this); l->reapply(); }
    return true;
}
inline Layout::~Layout() {
    // detach first, so deleting a layout by hand leaves no dangling pointer behind (no double free later)
    if (parentLayout_) {
        auto& v = parentLayout_->items_;
        for (size_t i = 0; i < v.size(); ++i) if (v[i].layout == this) { v.erase(v.begin() + i); break; }
    }
    if (installedOn_ && installedOn_->layout_ == this) installedOn_->layout_ = nullptr;
    std::vector<Item> items; items.swap(items_);
    for (auto& it : items) if (it.layout) { it.layout->parentLayout_ = nullptr; delete it.layout; }   // nested layouts owned; widgets not
}
inline void Widget::relayout() { if (layout_) layout_->apply(contentsRect()); }
inline Size Widget::sizeHint() const { return layout_ ? layout_->sizeHint() : Size(100, 24); }

/* ================= 10. Timer ================= */

class Timer {
public:
    Timer() { g_timers().push_back(this); }
    ~Timer() {
        auto& v = g_timers();
        v.erase(std::remove(v.begin(), v.end(), this), v.end());
    }
    void start(int msec) { interval_ = msec; deadline_ = nowMs() + msec; active_ = true; }
    void stop() { active_ = false; }
    bool isActive() const { return active_; }
    void setSingleShot(bool s) { single_ = s; }
    void setInterval(int msec) { interval_ = msec; }
    static void singleShot(int msec, std::function<void()> f) {
        if (!f) return;                                   // an empty callback would throw when called
        Timer* t = new Timer();
        t->single_ = true;
        t->autoDelete_ = true;                            // deleted by the loop AFTER its signal returns
        t->timeout.connect(std::move(f));
        t->start(msec);
    }
    static void deletePendingSingleShots() {              // Application's destructor: no leak at exit
        std::vector<Timer*> v = g_timers();
        for (Timer* t : v) if (t->autoDelete_) delete t;
    }

    Signal<> timeout;

    // internal state (Application reads these)
    long long deadline_ = 0;
    int interval_ = 0;
    bool active_ = false, single_ = false, autoDelete_ = false;

    static std::vector<Timer*>& g_timers() { static std::vector<Timer*> v; return v; }
};

/* ================= 11. Application ================= */

class Application {
public:
    Application(int& argc, char** argv);
    ~Application();
    static Application* instance() { return g_app_; }
    static void quit() { if (g_app_) g_app_->quit_ = true; }

    int exec() { while (!quit_) execStep(); return 0; }
    void execStep();

    static int fontHeight() { return platformFontHeight(theme()->fontPx); }
    static Size measureText(const String& s) { return platformMeasure(s, theme()->fontPx); }

    /* dispatch (called by platform layer) */
    void deliverPress(Widget* top, int x, int y, int button);
    void deliverMove(Widget* top, int x, int y);
    void deliverRelease(Widget* top, int x, int y, int button);
    void deliverKey(Widget* top, const KeyEvent& ke);
    void requestClose(Widget* top);
    void deliverWheel(Widget* top, int x, int y, int dx, int dy, bool shift = false);

    /* run f on the GUI thread - callable from ANY thread (it wakes the event loop) */
    static void post(std::function<void()> f);
    void runPosted();
    /* the system clipboard (plain text) */
    static void setClipboardText(const String& t);
    static String clipboardText();
    /* in-window popups (combo box lists, menus): drawn over the window; a click outside closes them */
    void openPopup(Widget* popup, Widget* owner);
    void closePopup(bool giveFocusBack = true);
    Widget* popupWidget() const { return popup_; }

    void setFocus(Widget* w);
    Widget* focusWidget() const { return focus_; }
    void forgetWidget(Widget* w);
    void registerTop(Widget* w);
    int visibleTopCount() const;
    bool quitting() const { return quit_; }
    int modalDepth_ = 0;
    /* modal windows (MessageBox): while one is open, clicks/keys for other windows are ignored */
    void pushModal(Widget* w) { modal_.push_back(w); modalDepth_++; }
    void popModal(Widget* w) {
        modal_.erase(std::remove(modal_.begin(), modal_.end(), w), modal_.end());
        if (modalDepth_ > 0) modalDepth_--;
    }
    bool blockedByModal(Widget* top) const { return !modal_.empty() && modal_.back() != top; }

private:
    void fireTimers();
    long long nextTimerMs();
    void focusNext(Widget* top, bool forward);
    void collectFocusable(Widget* w, std::vector<Widget*>& out);

    static Application* g_app_;
    bool quit_ = false;
    Widget* focus_ = nullptr;
    Widget* pressed_ = nullptr;
    Widget* hovered_ = nullptr;
    std::vector<Widget*> tops_;
    std::vector<Widget*> modal_;
    Widget* popup_ = nullptr;
    Widget* popupOwner_ = nullptr;
    long long lastPressMs_ = 0;                  // double-click detection (the same on every platform)
    int lastPressX_ = -100, lastPressY_ = -100;
    Widget* lastPressW_ = nullptr;
    bool insidePopup(Widget* top, int x, int y) const {
        if (!popup_ || popup_->topLevel() != top) return false;
        Point pp = popup_->posInWindow();
        return x >= pp.x && y >= pp.y && x < pp.x + popup_->width() && y < pp.y + popup_->height();
    }
#ifdef __APPLE__
    // Cocoa keeps its own state in globals below the class
#else
public:
    Display* xdpy_ = nullptr;
    int xfd_ = -1;
    GC xgc_ = nullptr;
    XFontSet xfs_ = nullptr;
    int fontAscent_ = 10, fontDescent_ = 3;
    Atom wmDelete_ = 0;
    std::map<XID, Widget*> wins_;
    void handleXEvent(const XEvent& e);
#endif
};

inline bool Widget::hasFocus() const {
    return Application::instance() && Application::instance()->focusWidget() == this;
}
inline void Widget::setFocus() { if (Application::instance()) Application::instance()->setFocus(this); }
inline void Widget::close() {
    if (Application::instance() && isWindow()) Application::instance()->requestClose(this);
    else hide();
}
inline void Widget::update() {
    if (!Application::instance()) return;
    Widget* top = topLevel();
    if (top->shown_ && top->native_) platformRepaint(top);
}
inline Widget::~Widget() {
    destroyed.emit();
    if (Application::instance()) Application::instance()->forgetWidget(this);
    if (parent_) {               // deleted on its own: take it out of the parent's layout too (no dangling item)
        if (parent_->layout_) parent_->layout_->removeWidget(this);
        parent_->removeChild(this);
    }
    // the layout only points at the children; drop it first so nothing re-lays out half-deleted widgets
    Layout* l = layout_; layout_ = nullptr;
    if (l) l->installedOn_ = nullptr;
    for (auto it = children_.rbegin(); it != children_.rend(); ++it) {
        (*it)->parent_ = nullptr;
        delete *it;
    }
    children_.clear();
    delete l;
    if (native_) platformClose(this);
}

/* ================= 12. widgets ================= */

class Label : public Widget {
public:
    explicit Label(const String& text = "", Widget* parent = nullptr) : Widget(parent), text_(text) {}
    void setText(const String& t) {
        if (t == text_) return;
        bool grow = Application::measureText(t).w != Application::measureText(text_).w;
        text_ = t;
        if (grow) updateGeometry(); else update();   // "--:--:--" -> "12:34:56" was cut off
    }
    String text() const { return text_; }
    void setAlignment(int f) { align_ = f; update(); }
    void setWordWrap(bool w) { wrap_ = w; update(); }
    Size sizeHint() const override {
        Size s = Application::measureText(text_);
        return Size(s.w + 4, Application::fontHeight() + 6);
    }
    void paintEvent(Painter& p) override {
        p.setPen(isEnabled() ? theme()->text : theme()->disabledText);
        if (!wrap_) { p.drawText(rect(), align_ | AlignVCenter, text_); return; }
        // simple greedy word wrap
        StringList words = text_.split(" ");
        int y = 2, maxW = width() - 4;
        String line;
        for (size_t i = 0; i < words.size(); ++i) {
            String trial = line.isEmpty() ? words[i] : line + " " + words[i];
            if (Application::measureText(trial).w > maxW && !line.isEmpty()) {
                p.drawText(2, y, line);
                y += Application::fontHeight() + 2;
                line = words[i];
            } else line = trial;
        }
        if (!line.isEmpty()) p.drawText(2, y, line);
    }
private:
    String text_;
    int align_ = AlignLeft;
    bool wrap_ = false;
};

class PushButton : public Widget {
public:
    explicit PushButton(const String& text = "", Widget* parent = nullptr) : Widget(parent), text_(text) {
        setFocusable(true);
    }
    void setText(const String& t) { if (t == text_) return; text_ = t; updateGeometry(); }
    String text() const { return text_; }
    Size sizeHint() const override {
        Size s = Application::measureText(text_);
        return Size(s.w + 24, Application::fontHeight() + 10);
    }
    void paintEvent(Painter& p) override {
        Theme* T = theme();
        Color face = !isEnabled() ? T->button
                   : (down_ && downInside_) ? T->buttonDown
                   : hover_ ? T->buttonHover : T->button;
        p.setBrush(face);
        p.fillRoundedRect(rect(), 5);
        p.setPen(T->border);
        p.setBrush(face);
        // outline (rounded-ish: 4 lines + corner dots avoided for brevity)
        p.drawRect(rect().adjusted(0, 0, -0, -0));
        p.setPen(isEnabled() ? T->text : T->disabledText);
        p.drawText(rect(), AlignHCenter | AlignVCenter, text_);
    }
    void mousePressEvent(MouseEvent& e) override {
        if (!isEnabled()) return;
        if (e.button == 1) { down_ = true; downInside_ = true; update(); }
    }
    void mouseMoveEvent(MouseEvent& e) override {
        if (down_) { bool in = rect().contains(e.x, e.y); if (in != downInside_) { downInside_ = in; update(); } }
    }
    void mouseReleaseEvent(MouseEvent& e) override {
        if (!down_) return;
        down_ = false;
        bool in = rect().contains(e.x, e.y);
        if (in && e.button == 1) clicked.emit();
        update();
    }
    void enterEvent() override { hover_ = true; update(); }
    void leaveEvent() override { hover_ = false; update(); }
    void keyPressEvent(KeyEvent& e) override {
        if (isEnabled() && (e.key == Key_Enter || e.ch == ' ')) clicked.emit();
    }
    Signal<> clicked;
private:
    String text_;
    bool down_ = false, hover_ = false, downInside_ = true;
};

class CheckBox : public Widget {
public:
    explicit CheckBox(const String& text = "", Widget* parent = nullptr) : Widget(parent), text_(text) {
        setFocusable(true);
    }
    void setText(const String& t) { if (t == text_) return; text_ = t; updateGeometry(); }
    String text() const { return text_; }
    bool isChecked() const { return checked_; }
    void setChecked(bool c, bool silent = false) {
        if (checked_ == c) return;
        checked_ = c;
        update();
        if (!silent) toggled.emit(checked_);
    }
    Size sizeHint() const override {
        Size s = Application::measureText(text_);
        return Size(24 + s.w + 6, Application::fontHeight() + 8);
    }
    void paintEvent(Painter& p) override {
        Theme* T = theme();
        int bh = 15, by = (height() - bh) / 2, bx = 3;
        p.setBrush(isEnabled() ? T->editBg : T->window);
        p.setPen(T->border);
        p.fillRect(bx, by, bh, bh);
        p.drawRect(bx, by, bh, bh);
        if (checked_) {
            p.setPen(T->accent);
            p.drawLine(bx + 3, by + bh / 2, bx + bh / 2 - 1, by + bh - 4);
            p.drawLine(bx + bh / 2 - 1, by + bh - 4, bx + bh - 3, by + 3);
        }
        p.setPen(isEnabled() ? T->text : T->disabledText);
        p.drawText(bx + bh + 7, (height() - Application::fontHeight()) / 2, text_);
    }
    void mousePressEvent(MouseEvent&) override {}
    void mouseReleaseEvent(MouseEvent& e) override {
        if (!isEnabled() || e.button != 1) return;
        if (rect().contains(e.x, e.y)) setChecked(!checked_);
    }
    void keyPressEvent(KeyEvent& e) override {
        if (isEnabled() && e.ch == ' ') setChecked(!checked_);
    }
    Signal<bool> toggled;
protected:
    String text_;
    bool checked_ = false;
};

class RadioButton : public CheckBox {
public:
    explicit RadioButton(const String& text = "", Widget* parent = nullptr) : CheckBox(text, parent) {}
    void paintEvent(Painter& p) override {
        Theme* T = theme();
        int bh = 15, by = (height() - bh) / 2, bx = 3;
        p.setBrush(isEnabled() ? T->editBg : T->window);
        p.setPen(T->border);
        p.fillEllipse(bx, by, bh, bh);
        if (checked_) {
            p.setBrush(T->accent);
            p.fillEllipse(bx + 4, by + 4, bh - 8, bh - 8);
        }
        p.setPen(isEnabled() ? T->text : T->disabledText);
        p.drawText(bx + bh + 7, (height() - Application::fontHeight()) / 2, text_);
    }
    void mouseReleaseEvent(MouseEvent& e) override {
        if (!isEnabled() || e.button != 1) return;
        if (!rect().contains(e.x, e.y) || checked_) return;
        if (parentWidget())          // auto-exclusive with sibling radio buttons
            for (auto c : parentWidget()->children())
                if (c != this && dynamic_cast<RadioButton*>(c))
                    static_cast<RadioButton*>(c)->setChecked(false, true);
        setChecked(true);
    }
    void keyPressEvent(KeyEvent& e) override {   // space selects (never un-selects) a radio button
        if (!isEnabled() || e.ch != ' ' || checked_) return;
        MouseEvent me; me.x = 1; me.y = 1; me.button = 1;
        mouseReleaseEvent(me);
    }
};

class LineEdit : public Widget {
public:
    explicit LineEdit(Widget* parent = nullptr) : Widget(parent) { setFocusable(true); }
    void setText(const String& t) {
        bool changed = t != text_;
        text_ = t; cur_ = anchor_ = text_.length(); scroll_ = 0; ensureCaret(); update();
        if (changed) textChanged.emit(text_);
    }
    String text() const { return text_; }
    void setPlaceholderText(const String& t) { ph_ = t; update(); }
    void setReadOnly(bool r) { ro_ = r; update(); }
    bool isReadOnly() const { return ro_; }
    Size sizeHint() const override { return Size(160, Application::fontHeight() + 10); }

    /* selection: from the anchor to the caret (Shift+arrows, mouse drag, double-click = word, Ctrl+A = all) */
    bool hasSelection() const { return anchor_ != cur_; }
    int selectionStart() const { return std::min(anchor_, cur_); }
    int selectionLength() const { return std::abs(anchor_ - cur_); }
    String selectedText() const { return text_.mid(selectionStart(), selectionLength()); }
    void setSelection(int start, int length) {
        int n = text_.length();
        start = std::max(0, std::min(start, n));
        anchor_ = start; cur_ = std::max(0, std::min(start + length, n));
        ensureCaret(); update();
    }
    void selectAll() { anchor_ = 0; cur_ = text_.length(); ensureCaret(); update(); }
    void deselect() { anchor_ = cur_; update(); }
    void copy() const { if (hasSelection()) Application::setClipboardText(selectedText()); }
    void cut() { if (ro_ || !hasSelection()) return; copy(); String b = text_; removeSelection(); finishEdit(b); }
    void paste() {
        if (ro_) return;
        String t = Application::clipboardText();
        String one;                                        // a single line: newlines become spaces
        for (int i = 0; i < t.length(); ++i) { uint32_t c = t.charAt(i); if (c == '\r') continue; one = one + String::fromCodepoint(c == '\n' || c == '\t' ? ' ' : c); }
        if (one.isEmpty()) return;
        String b = text_; removeSelection(); insert(one); finishEdit(b);
    }

    void paintEvent(Painter& p) override {
        Theme* T = theme();
        p.setBrush(isEnabled() ? T->editBg : T->window);
        p.setPen(hasFocus() ? T->accent : T->border);
        p.fillRect(rect());
        p.drawRect(rect());
        p.pushClip(rect().adjusted(5, 1, -5, -1));
        int ty = (height() - Application::fontHeight()) / 2;
        String vis = text_.mid(scroll_);
        if (text_.isEmpty() && !hasFocus() && !ph_.isEmpty()) {
            p.setPen(T->placeholder);
            p.drawText(5, ty, ph_);
        } else {
            if (hasSelection()) {
                int a = std::max(selectionStart(), scroll_), b = selectionStart() + selectionLength();
                if (b > a) {
                    int xa = 5 + Application::measureText(text_.mid(scroll_, a - scroll_)).w;
                    int xb = 5 + Application::measureText(text_.mid(scroll_, b - scroll_)).w;
                    p.fillRect(Rect(xa, ty - 1, xb - xa, Application::fontHeight() + 2), hasFocus() ? Color(180, 210, 250) : T->track);
                }
            }
            p.setPen(isEnabled() ? T->text : T->disabledText);
            p.drawText(5, ty, vis);
        }
        if (hasFocus() && isEnabled() && !ro_) {
            int cx = 5 + Application::measureText(text_.mid(scroll_, cur_ - scroll_)).w;
            p.setPen(T->text);
            p.drawLine(cx, ty - 1, cx, ty + Application::fontHeight() + 1);
        }
        p.popClip();
    }
    void mousePressEvent(MouseEvent& e) override {
        if (!isEnabled()) return;
        setFocus();
        setCaretFromX(e.x);
        if (e.clicks >= 2) selectWord();
        else if (!shiftHeld_) anchor_ = cur_;
        dragging_ = true;
        update();
    }
    void mouseMoveEvent(MouseEvent& e) override {
        if (!dragging_) return;
        if (e.x < 5 && scroll_ > 0) --scroll_;                 // dragging past the edges scrolls
        setCaretFromX(e.x); ensureCaret(); update();
    }
    void mouseReleaseEvent(MouseEvent&) override { dragging_ = false; }
    void keyPressEvent(KeyEvent& e) override {
        if (!isEnabled()) return;
        shiftHeld_ = e.shift;
        if (e.ctrl) {
            uint32_t c = e.ch | 0x20;
            if (c == 'a') selectAll(); else if (c == 'c') copy(); else if (c == 'x') cut(); else if (c == 'v') paste();
            return;
        }
        int len = text_.length();
        String before = text_;
        bool move = true;
        switch (e.key) {
        case Key_Left:  if (hasSelection() && !e.shift) cur_ = selectionStart(); else if (cur_ > 0) --cur_; break;
        case Key_Right: if (hasSelection() && !e.shift) cur_ = selectionStart() + selectionLength(); else if (cur_ < len) ++cur_; break;
        case Key_Home:  cur_ = 0; break;
        case Key_End:   cur_ = len; break;
        default: move = false;
        }
        if (move) { if (!e.shift) anchor_ = cur_; ensureCaret(); update(); return; }
        switch (e.key) {
        case Key_Enter: editingFinished.emit(text_); return;
        case Key_Backspace:
            if (ro_) return;
            if (hasSelection()) removeSelection();
            else if (cur_ > 0) { text_ = text_.left(cur_ - 1) + text_.mid(cur_); --cur_; anchor_ = cur_; }
            break;
        case Key_Delete:
            if (ro_) return;
            if (hasSelection()) removeSelection();
            else if (cur_ < len) text_ = text_.left(cur_) + text_.mid(cur_ + 1);
            break;
        default:
            if (e.ch >= 32 && !ro_) { removeSelection(); insert(String::fromCodepoint(e.ch)); }
            else return;
        }
        finishEdit(before);
    }
    void focusOutEvent() override { dragging_ = false; update(); }
    Signal<const String&> textChanged;
    Signal<const String&> editingFinished;

private:
    String text_, ph_;
    int cur_ = 0, anchor_ = 0, scroll_ = 0;
    bool ro_ = false, dragging_ = false, shiftHeld_ = false;
    void removeSelection() {
        if (!hasSelection()) return;
        int a = selectionStart();
        text_ = text_.left(a) + text_.mid(a + selectionLength());
        cur_ = anchor_ = a;
    }
    void insert(const String& t) { text_ = text_.left(cur_) + t + text_.mid(cur_); cur_ += t.length(); anchor_ = cur_; }
    void finishEdit(const String& before) { ensureCaret(); update(); if (text_ != before) textChanged.emit(text_); }
    void selectWord() {
        auto word = [](uint32_t c) { return c == '_' || (c >= '0' && c <= '9') || ((c | 0x20) >= 'a' && (c | 0x20) <= 'z') || c >= 0x80; };
        int a = cur_, b = cur_, n = text_.length();
        while (a > 0 && word(text_.charAt(a - 1))) --a;
        while (b < n && word(text_.charAt(b))) ++b;
        anchor_ = a; cur_ = b; ensureCaret();
    }
    void ensureCaret() {
        if (cur_ < scroll_) scroll_ = cur_;
        int avail = width() - 12;
        if (avail < 10) avail = 10;
        while (scroll_ < cur_ &&
               Application::measureText(text_.mid(scroll_, cur_ - scroll_)).w > avail)
            ++scroll_;
    }
    void setCaretFromX(int x) {
        int best = scroll_, n = text_.length();
        for (int i = scroll_; i <= n; ++i) {
            int w = Application::measureText(text_.mid(scroll_, i - scroll_)).w + 5;
            if (w <= x) best = i; else break;
        }
        cur_ = best;
    }
};

class Slider : public Widget {
public:
    explicit Slider(Widget* parent = nullptr) : Widget(parent) { setFocusable(true); }
    void setRange(int lo, int hi) { min_ = lo; max_ = hi; setValue(value_); }
    void setValue(int v) {
        v = std::max(min_, std::min(max_, v));
        if (v == value_) return;
        value_ = v;
        update();
        valueChanged.emit(value_);
    }
    int value() const { return value_; }
    Size sizeHint() const override { return Size(140, 22); }
    void paintEvent(Painter& p) override {
        Theme* T = theme();
        int pad = 8, kw = 16, cy = height() / 2;
        p.setBrush(T->track);
        p.fillRect(pad, cy - 2, width() - 2 * pad, 4);
        int track = width() - 2 * pad - kw;
        int kx = pad + (max_ > min_ ? (value_ - min_) * track / (max_ - min_) : 0);
        p.setBrush(isEnabled() ? T->knob : T->window);
        p.setPen(T->border);
        p.fillRoundedRect(Rect(kx, cy - kw / 2, kw, kw), 4);
        p.setPen(T->border);
        p.drawRect(Rect(kx, cy - kw / 2, kw, kw));
    }
    void mousePressEvent(MouseEvent& e) override { if (isEnabled() && e.button == 1) { drag_ = true; setFromX(e.x); } }
    void mouseMoveEvent(MouseEvent& e) override { if (drag_) setFromX(e.x); }
    void mouseReleaseEvent(MouseEvent&) override { drag_ = false; }
    void keyPressEvent(KeyEvent& e) override {     // it takes focus, so the arrow keys should move it
        if (!isEnabled()) return;
        int step = std::max(1, (max_ - min_) / 20);
        if (e.key == Key_Left || e.key == Key_Down) setValue(value_ - step);
        else if (e.key == Key_Right || e.key == Key_Up) setValue(value_ + step);
        else if (e.key == Key_Home) setValue(min_);
        else if (e.key == Key_End) setValue(max_);
    }
    Signal<int> valueChanged;
private:
    int min_ = 0, max_ = 100, value_ = 0;
    bool drag_ = false;
    void setFromX(int x) {
        int pad = 8, kw = 16;
        int track = std::max(1, width() - 2 * pad - kw);
        double f = (x - pad - kw / 2.0) / track;
        f = std::max(0.0, std::min(1.0, f));
        setValue(min_ + (int)(f * (max_ - min_) + 0.5));
    }
};

class ProgressBar : public Widget {
public:
    explicit ProgressBar(Widget* parent = nullptr) : Widget(parent) {}
    void setValue(int v) { v = std::max(0, std::min(100, v)); if (v == value_) return; value_ = v; update(); }
    int value() const { return value_; }
    void setColor(const Color& c) { fill_ = c; update(); }
    Size sizeHint() const override { return Size(140, 18); }
    void paintEvent(Painter& p) override {
        Theme* T = theme();
        p.setBrush(T->panel);
        p.setPen(T->border);
        p.fillRect(rect());
        p.drawRect(rect());
        int fw = (width() - 4) * value_ / 100;
        if (fw > 0) {
            p.setBrush(fill_);
            p.fillRect(2, 2, fw, height() - 4);
        }
        p.setPen(T->text);
        p.drawText(rect(), AlignHCenter | AlignVCenter, String::number(value_) + "%");
    }
private:
    int value_ = 0;
    Color fill_ = theme()->accent;
};

/* ================= 13. MessageBox (modal helper) ================= */

/* ================= 12b. the widgets package: threads, lists, combo/spin boxes, text editor, tabs,
 *                    group box, scroll area, grid layout, menus ================= */

/* --- small drawing helpers shared by the widgets --- */
inline void mqDrawArrow(Painter& p, int cx, int cy, int dir, const Color& c) {   // dir 0 down, 1 up, 2 right
    p.setPen(c);
    for (int i = 0; i < 4; ++i) {
        if (dir == 0) p.drawLine(cx - 3 + i, cy - 1 + i, cx + 3 - i, cy - 1 + i);
        else if (dir == 1) p.drawLine(cx - 3 + i, cy + 2 - i, cx + 3 - i, cy + 2 - i);
        else p.drawLine(cx - 1 + i, cy - 3 + i, cx - 1 + i, cy + 3 - i);
    }
}
/* a vertical scroll bar painted inside a widget (lists, text editor, scroll area). value 0..max, page = visible part */
struct ScrollBarState {
    int value = 0, max = 0, page = 1;
    bool dragging = false; int dragOffset = 0;
    static int thickness() { return 12; }
    void clamp() { max = std::max(0, max); value = std::max(0, std::min(value, max)); }
    Rect thumb(const Rect& track) const {
        if (max <= 0) return track;
        int total = max + page;
        int th = std::max(18, (int)((long long)track.h * page / std::max(1, total)));
        if (th > track.h) th = track.h;
        int ty = track.y + (int)((long long)(track.h - th) * value / max);
        return Rect(track.x, ty, track.w, th);
    }
    void paint(Painter& p, const Rect& track) const {
        p.fillRect(track, theme()->window);
        if (max <= 0) return;
        Rect t = thumb(track).adjusted(2, 1, -2, -1);
        p.fillRect(t, dragging ? theme()->border : theme()->track);
    }
    bool press(const Rect& track, int y) {       // true = the click was on the bar
        if (max <= 0) return false;
        Rect t = thumb(track);
        if (y >= t.y && y < t.y + t.h) { dragging = true; dragOffset = y - t.y; return true; }
        value += (y < t.y ? -page : page); clamp(); return true;
    }
    void drag(const Rect& track, int y) {
        if (!dragging || max <= 0) return;
        Rect t = thumb(track);
        int room = track.h - t.h; if (room <= 0) return;
        value = (int)((long long)(y - dragOffset - track.y) * max / room); clamp();
    }
};

/* ---------------- ElapsedTimer (like QElapsedTimer) ----------------
   Measures time with the monotonic clock (not affected by clock changes). Milliseconds. */
class ElapsedTimer {
public:
    void start() { t0_ = clock::now(); valid_ = true; }
    long long restart() { long long e = elapsed(); start(); return e; }   // returns the time before the restart
    long long elapsed() const { return valid_ ? std::chrono::duration_cast<std::chrono::milliseconds>(clock::now() - t0_).count() : -1; }
    long long nsecsElapsed() const { return valid_ ? std::chrono::duration_cast<std::chrono::nanoseconds>(clock::now() - t0_).count() : -1; }
    bool hasExpired(long long ms) const { return valid_ && ms >= 0 && elapsed() > ms; }
    bool isValid() const { return valid_; }
    void invalidate() { valid_ = false; }
private:
    typedef std::chrono::steady_clock clock;
    clock::time_point t0_;
    bool valid_ = false;
};

/* ---------------- Thread ----------------
   Runs a function on its own thread. Widgets may only be touched on the GUI thread: from the worker,
   use Application::post([..]{ label->setText(..); }) (or Thread::runOnGuiThread). `finished` is emitted
   on the GUI thread when the work returns. The destructor waits for the work to end. */
class Thread {
public:
    Thread() : state_(std::make_shared<State>()) {}
    ~Thread() { wait(); }
    Thread(const Thread&) = delete; Thread& operator=(const Thread&) = delete;
    bool start(std::function<void()> work) {
        if (!work || isRunning()) return false;
        wait();                                        // join a previous run
        state_->running = true;
        std::weak_ptr<State> weak = state_;
        Thread* self = this;
        t_ = std::thread([work, weak, self]() {
            try { work(); } catch (...) {}
            Application::post([weak, self]() {         // back on the GUI thread
                auto s = weak.lock(); if (!s) return;  // the Thread object is gone: nobody to tell
                s->running = false; self->finished.emit();
            });
        });
        return true;
    }
    void wait() { if (t_.joinable()) t_.join(); }
    bool isRunning() const { return state_->running; }
    static void runOnGuiThread(std::function<void()> f) { Application::post(std::move(f)); }
    static void msleep(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
    Signal<> finished;
private:
    struct State { std::atomic<bool> running{false}; };
    std::shared_ptr<State> state_;
    std::thread t_;
};

/* ---------------- ListWidget ---------------- */
class ListWidget : public Widget {
public:
    explicit ListWidget(Widget* parent = nullptr) : Widget(parent) { setFocusable(true); }
    void addItem(const String& s) { items_.push_back(s); changed(); }
    void addItems(const StringList& l) { for (auto& s : l) items_.push_back(s); changed(); }
    void insertItem(int row, const String& s) { row = std::max(0, std::min(row, count())); items_.insert(items_.begin() + row, s); if (cur_ >= row) ++cur_; changed(); }
    void removeItem(int row) {
        if (row < 0 || row >= count()) return;
        items_.erase(items_.begin() + row);
        if (cur_ >= count()) { cur_ = count() - 1; currentRowChanged.emit(cur_); }
        else if (cur_ > row) --cur_;
        changed();
    }
    void clear() { items_.clear(); bool had = cur_ != -1; cur_ = -1; sb_.value = 0; changed(); if (had) currentRowChanged.emit(-1); }
    void setItemText(int row, const String& s) { if (row >= 0 && row < count()) { items_[row] = s; update(); } }
    int count() const { return (int)items_.size(); }
    String item(int row) const { return (row >= 0 && row < count()) ? items_[row] : String(); }
    int currentRow() const { return cur_; }
    String currentText() const { return item(cur_); }
    void setCurrentRow(int r) {
        r = std::max(-1, std::min(r, count() - 1));
        if (r == cur_) return;
        cur_ = r; ensureVisible(r); update(); currentRowChanged.emit(cur_);
    }
    int rowHeight() const { return Application::fontHeight() + 8; }
    int firstVisibleRow() const { return sb_.value; }
    void scrollToRow(int r) { ensureVisible(r); update(); }
    Size sizeHint() const override { return Size(180, rowHeight() * 6 + 4); }

    void paintEvent(Painter& p) override {
        Theme* T = theme();
        p.setBrush(T->editBg); p.fillRect(rect());
        p.setPen(hasFocus() ? T->accent : T->border); p.drawRect(rect());
        layoutBar();
        Rect inner(1, 1, width() - 2 - (sb_.max > 0 ? ScrollBarState::thickness() : 0), height() - 2);
        p.pushClip(inner);
        int rh = rowHeight(), first = sb_.value;
        for (int r = first, y = 1; r < count() && y < height(); ++r, y += rh) {
            if (r == cur_) { p.fillRect(Rect(1, y, inner.w, rh), hasFocus() ? T->accent : T->track); p.setPen(hasFocus() ? Color(255, 255, 255) : T->text); }
            else p.setPen(isEnabled() ? T->text : T->disabledText);
            p.drawText(6, y + (rh - Application::fontHeight()) / 2, items_[r]);
        }
        p.popClip();
        if (sb_.max > 0) sb_.paint(p, barRect());
    }
    void mousePressEvent(MouseEvent& e) override {
        if (!isEnabled()) return;
        setFocus(); layoutBar();
        if (sb_.max > 0 && e.x >= barRect().x) { sb_.press(barRect(), e.y); update(); return; }
        int r = rowAt(e.y);
        if (r >= 0) { setCurrentRow(r); if (e.clicks >= 2) itemActivated.emit(r); }
        update();
    }
    void mouseMoveEvent(MouseEvent& e) override { if (sb_.dragging) { sb_.drag(barRect(), e.y); update(); } else if (dragSelect_) { int r = rowAt(e.y); if (r >= 0) setCurrentRow(r); } }
    void mouseReleaseEvent(MouseEvent&) override { sb_.dragging = false; update(); }
    bool wheelEvent(WheelEvent& e) override { layoutBar(); if (sb_.max <= 0) return false; sb_.value -= e.dy * 3; sb_.clamp(); update(); return true; }
    void keyPressEvent(KeyEvent& e) override {
        if (!isEnabled() || count() == 0) return;
        int page = std::max(1, visibleRows() - 1), r = cur_;
        switch (e.key) {
        case Key_Up: r = std::max(0, cur_ - 1); break;
        case Key_Down: r = std::min(count() - 1, cur_ + 1); break;
        case Key_PageUp: r = std::max(0, cur_ - page); break;
        case Key_PageDown: r = std::min(count() - 1, cur_ + page); break;
        case Key_Home: r = 0; break;
        case Key_End: r = count() - 1; break;
        case Key_Enter: if (cur_ >= 0) itemActivated.emit(cur_); return;
        default: return;
        }
        setCurrentRow(r);
    }
    Signal<int> currentRowChanged;
    Signal<int> itemActivated;          // double-click or Enter
    bool dragSelect_ = true;            // dragging with the button down moves the selection (combo popup)

protected:
    std::vector<String> items_;
    int cur_ = -1;
    ScrollBarState sb_;
    int visibleRows() const { return std::max(1, (height() - 2) / rowHeight()); }
    Rect barRect() const { return Rect(width() - 1 - ScrollBarState::thickness(), 1, ScrollBarState::thickness(), height() - 2); }
    void layoutBar() { sb_.page = visibleRows(); sb_.max = count() - sb_.page; sb_.clamp(); }
    int rowAt(int y) const { if (y < 1) return -1; int r = sb_.value + (y - 1) / rowHeight(); return (r >= 0 && r < count()) ? r : -1; }
    void ensureVisible(int r) {
        layoutBar(); if (r < 0) return;
        if (r < sb_.value) sb_.value = r;
        else if (r >= sb_.value + sb_.page) sb_.value = r - sb_.page + 1;
        sb_.clamp();
    }
    void changed() { layoutBar(); update(); }
};

/* ---------------- ComboBox ----------------
   The list opens as an overlay inside the window (below the box, or above it when there's no room). */
class ComboBox : public Widget {
public:
    explicit ComboBox(Widget* parent = nullptr) : Widget(parent) {
        setFocusable(true);
        popup_.dragSelect_ = true; popup_.setMouseTracking(true);
        popup_.itemActivated.connect([this](int r) { choose(r); });
        popup_.chosenByRelease = [this](int r) { choose(r); };
    }
    ~ComboBox() override { if (popupOpen()) Application::instance()->closePopup(); popup_.parentWidget() ? popup_.parentWidget()->removeChild(&popup_) : (void)0; }
    void addItem(const String& s) { items_.push_back(s); if (cur_ < 0) setCurrentIndex(0); update(); }
    void addItems(const StringList& l) { for (auto& s : l) addItem(s); }
    void clear() { items_.clear(); cur_ = -1; update(); currentIndexChanged.emit(-1); }
    int count() const { return (int)items_.size(); }
    String itemText(int i) const { return (i >= 0 && i < count()) ? items_[i] : String(); }
    int currentIndex() const { return cur_; }
    String currentText() const { return itemText(cur_); }
    void setCurrentIndex(int i) {
        if (i < -1 || i >= count() || i == cur_) return;
        cur_ = i; update(); currentIndexChanged.emit(cur_);
    }
    Size sizeHint() const override {
        int w = 60; for (auto& s : items_) w = std::max(w, Application::measureText(s).w);
        return Size(w + 36, Application::fontHeight() + 10);
    }
    void paintEvent(Painter& p) override {
        Theme* T = theme();
        p.setBrush(hover_ ? T->buttonHover : T->button); p.fillRect(rect());
        p.setPen(hasFocus() ? T->accent : T->border); p.drawRect(rect());
        p.pushClip(Rect(1, 1, width() - 24, height() - 2));
        p.setPen(isEnabled() ? T->text : T->disabledText);
        p.drawText(7, (height() - Application::fontHeight()) / 2, currentText());
        p.popClip();
        mqDrawArrow(p, width() - 12, height() / 2, 0, isEnabled() ? T->text : T->disabledText);
    }
    void enterEvent() override { hover_ = true; update(); }
    void leaveEvent() override { hover_ = false; update(); }
    void mousePressEvent(MouseEvent&) override { if (isEnabled() && count() > 0) showPopup(); }
    bool wheelEvent(WheelEvent& e) override {
        if (!isEnabled() || count() == 0) return false;
        setCurrentIndex(std::max(0, std::min(count() - 1, cur_ - e.dy))); activated.emit(cur_); return true;
    }
    void keyPressEvent(KeyEvent& e) override {
        if (!isEnabled() || count() == 0) return;
        if (e.key == Key_Up && cur_ > 0) { setCurrentIndex(cur_ - 1); activated.emit(cur_); }
        else if (e.key == Key_Down && cur_ < count() - 1) { setCurrentIndex(cur_ + 1); activated.emit(cur_); }
        else if (e.key == Key_Enter || e.ch == ' ') showPopup();
    }
    void showPopup() {
        Widget* top = topLevel();
        popup_.clear(); for (auto& s : items_) popup_.addItem(s);
        int rh = popup_.rowHeight(), want = std::min(count(), 10) * rh + 4;
        Point at = posInWindow();
        int below = top->height() - (at.y + height()), above = at.y;
        int h = std::min(want, std::max(below, above));
        int y = (below >= want || below >= above) ? at.y + height() : at.y - h;
        if (h < rh + 4) h = std::min(want, top->height()), y = std::max(0, top->height() - h);
        popup_.setGeometry(std::max(0, std::min(at.x, top->width() - width())), y, width(), h);
        popup_.setCurrentRow(cur_);
        Application::instance()->openPopup(&popup_, this);
    }
    bool popupOpen() const { return Application::instance() && Application::instance()->popupWidget() == &popup_; }
    Signal<int> currentIndexChanged;
    Signal<int> activated;              // the user picked an item (also when it is the same one)
private:
    struct Popup : public ListWidget {
        std::function<void(int)> chosenByRelease;
        void mouseReleaseEvent(MouseEvent& e) override {
            bool wasBar = sb_.dragging; ListWidget::mouseReleaseEvent(e);
            if (!wasBar && e.x < width() - (sb_.max > 0 ? ScrollBarState::thickness() : 0)) { int r = rowAt(e.y); if (r >= 0 && chosenByRelease) chosenByRelease(r); }
        }
        void keyPressEvent(KeyEvent& e) override {
            if (e.key == Key_Escape) { Application::instance()->closePopup(); return; }
            ListWidget::keyPressEvent(e);
        }
    };
    void choose(int r) { Application::instance()->closePopup(); setCurrentIndex(r); activated.emit(r); setFocus(); }
    std::vector<String> items_;
    int cur_ = -1;
    bool hover_ = false;
    Popup popup_;
};

/* ---------------- SpinBox ---------------- */
class SpinBox : public Widget {
public:
    explicit SpinBox(Widget* parent = nullptr) : Widget(parent) {
        setFocusable(true);
        repeat_.timeout.connect([this]() { step(dir_); repeat_.start(60); });
    }
    void setRange(int lo, int hi) { if (lo > hi) std::swap(lo, hi); min_ = lo; max_ = hi; setValue(value_); }
    void setMinimum(int v) { setRange(v, std::max(v, max_)); }
    void setMaximum(int v) { setRange(std::min(min_, v), v); }
    void setSingleStep(int s) { step_ = std::max(1, s); }
    void setPrefix(const String& s) { prefix_ = s; update(); }
    void setSuffix(const String& s) { suffix_ = s; update(); }
    int value() const { return value_; }
    int minimum() const { return min_; } int maximum() const { return max_; }
    void setValue(int v) {
        v = std::max(min_, std::min(max_, v));
        editing_ = false;
        if (v == value_) { update(); return; }
        value_ = v; update(); valueChanged.emit(value_);
    }
    void stepUp() { step(1); } void stepDown() { step(-1); }
    Size sizeHint() const override { return Size(std::max(70, Application::measureText(prefix_ + String::number(max_) + suffix_).w + 34), Application::fontHeight() + 10); }
    void paintEvent(Painter& p) override {
        Theme* T = theme();
        p.setBrush(isEnabled() ? T->editBg : T->window); p.fillRect(rect());
        p.setPen(hasFocus() ? T->accent : T->border); p.drawRect(rect());
        int bx = width() - 18;
        p.setBrush(dir_ > 0 && repeat_.isActive() ? T->buttonDown : T->button); p.fillRect(Rect(bx, 1, 17, height() / 2 - 1));
        p.setBrush(dir_ < 0 && repeat_.isActive() ? T->buttonDown : T->button); p.fillRect(Rect(bx, height() / 2, 17, height() - height() / 2 - 1));
        p.setPen(T->border); p.drawLine(bx, 1, bx, height() - 2); p.drawLine(bx, height() / 2, width() - 2, height() / 2);
        mqDrawArrow(p, bx + 9, height() / 4 + 1, 1, T->text); mqDrawArrow(p, bx + 9, height() * 3 / 4 - 1, 0, T->text);
        p.pushClip(Rect(1, 1, bx - 2, height() - 2));
        p.setPen(isEnabled() ? T->text : T->disabledText);
        String s = editing_ ? edit_ : prefix_ + String::number(value_) + suffix_;
        int ty = (height() - Application::fontHeight()) / 2;
        p.drawText(6, ty, s);
        if (hasFocus() && editing_) { int cx = 6 + Application::measureText(edit_).w; p.drawLine(cx, ty - 1, cx, ty + Application::fontHeight() + 1); }
        p.popClip();
    }
    void mousePressEvent(MouseEvent& e) override {
        if (!isEnabled()) return;
        setFocus();
        if (e.x >= width() - 18) { dir_ = e.y < height() / 2 ? 1 : -1; commitEdit(); step(dir_); repeat_.start(400); }
    }
    void mouseReleaseEvent(MouseEvent&) override { repeat_.stop(); dir_ = 0; update(); }
    bool wheelEvent(WheelEvent& e) override { if (!isEnabled()) return false; commitEdit(); step(e.dy > 0 ? 1 : -1); return true; }
    void keyPressEvent(KeyEvent& e) override {
        if (!isEnabled()) return;
        if (e.key == Key_Up) { commitEdit(); step(1); return; }
        if (e.key == Key_Down) { commitEdit(); step(-1); return; }
        if (e.key == Key_PageUp) { commitEdit(); step(10); return; }
        if (e.key == Key_PageDown) { commitEdit(); step(-10); return; }
        if (e.key == Key_Enter) { commitEdit(); editingFinished.emit(value_); return; }
        if (e.key == Key_Escape) { editing_ = false; update(); return; }
        if (e.key == Key_Backspace) { if (!editing_) { editing_ = true; edit_ = String::number(value_); } edit_ = edit_.left(edit_.length() - 1); update(); return; }
        if (!e.ctrl && ((e.ch >= '0' && e.ch <= '9') || (e.ch == '-' && min_ < 0))) {
            if (!editing_) { editing_ = true; edit_ = String(); }
            edit_ = edit_ + String::fromCodepoint(e.ch); update();
        }
    }
    void focusOutEvent() override { commitEdit(); }
    Signal<int> valueChanged;
    Signal<int> editingFinished;
private:
    void step(int n) { setValue((int)std::max<long long>(INT_MIN, std::min<long long>(INT_MAX, (long long)value_ + (long long)n * step_))); }
    void commitEdit() { if (!editing_) return; bool ok = false; int v = edit_.toInt(&ok); editing_ = false; if (ok) setValue(v); else update(); }
    int value_ = 0, min_ = 0, max_ = 99, step_ = 1, dir_ = 0;
    String prefix_, suffix_, edit_;
    bool editing_ = false;
    Timer repeat_;
};

/* ---------------- TextEdit (multi-line plain text) ---------------- */
class TextEdit : public Widget {
public:
    explicit TextEdit(Widget* parent = nullptr) : Widget(parent) { setFocusable(true); lines_.push_back(String()); }
    void setPlainText(const String& t) {
        lines_.clear();
        for (auto& l : t.split("\n", true)) lines_.push_back(l);
        if (lines_.empty()) lines_.push_back(String());
        cl_ = cc_ = al_ = ac_ = 0; sb_.value = 0; hscroll_ = 0;
        update(); textChanged.emit();
    }
    String toPlainText() const { String out; for (size_t i = 0; i < lines_.size(); ++i) { if (i) out = out + "\n"; out = out + lines_[i]; } return out; }
    void append(const String& t) {
        bool empty = lines_.size() == 1 && lines_[0].isEmpty();
        for (auto& l : t.split("\n", true)) { if (empty) { lines_[0] = l; empty = false; } else lines_.push_back(l); }
        layoutBar(); sb_.value = sb_.max; update(); textChanged.emit();
    }
    void clear() { setPlainText(String()); }
    void setReadOnly(bool r) { ro_ = r; update(); }
    bool isReadOnly() const { return ro_; }
    int lineCount() const { return (int)lines_.size(); }
    int cursorLine() const { return cl_; } int cursorColumn() const { return cc_; }
    int firstVisibleLine() const { return sb_.value; }
    bool hasSelection() const { return al_ != cl_ || ac_ != cc_; }
    String selectedText() const {
        if (!hasSelection()) return String();
        int l0, c0, l1, c1; selRange(l0, c0, l1, c1);
        if (l0 == l1) return lines_[l0].mid(c0, c1 - c0);
        String out = lines_[l0].mid(c0);
        for (int l = l0 + 1; l < l1; ++l) out = out + "\n" + lines_[l];
        return out + "\n" + lines_[l1].left(c1);
    }
    void selectAll() { al_ = 0; ac_ = 0; cl_ = lineCount() - 1; cc_ = lines_[cl_].length(); update(); }
    void copy() const { if (hasSelection()) Application::setClipboardText(selectedText()); }
    void cut() { if (hasSelection() && !ro_) { copy(); removeSelection(); edited(); } }
    void paste() { if (ro_) return; String t = Application::clipboardText(); if (!t.isEmpty()) { removeSelection(); insertText(t); edited(); } }
    Size sizeHint() const override { return Size(260, lineHeight() * 8 + 8); }
    int lineHeight() const { return Application::fontHeight() + 3; }

    void paintEvent(Painter& p) override {
        Theme* T = theme();
        p.setBrush(isEnabled() ? T->editBg : T->window); p.fillRect(rect());
        p.setPen(hasFocus() ? T->accent : T->border); p.drawRect(rect());
        layoutBar();
        Rect inner(4, 3, textWidth(), height() - 6);
        p.pushClip(inner);
        int l0, c0, l1, c1; selRange(l0, c0, l1, c1);
        int lh = lineHeight();
        for (int l = sb_.value, y = 3; l < lineCount() && y < height(); ++l, y += lh) {
            const String& s = lines_[l];
            int x0 = 4 - hscroll_;
            if (hasSelection() && l >= l0 && l <= l1) {
                int a = (l == l0) ? c0 : 0, b = (l == l1) ? c1 : s.length();
                int xa = x0 + Application::measureText(s.left(a)).w, xb = x0 + Application::measureText(s.left(b)).w + (l < l1 ? 6 : 0);
                p.fillRect(Rect(xa, y, std::max(1, xb - xa), lh), hasFocus() ? Color(180, 210, 250) : T->track);
            }
            p.setPen(isEnabled() ? T->text : T->disabledText);
            p.drawText(x0, y + 1, s);
            if (l == cl_ && hasFocus() && !ro_) { int cx = x0 + Application::measureText(s.left(cc_)).w; p.drawLine(cx, y, cx, y + lh - 1); }
        }
        p.popClip();
        if (sb_.max > 0) sb_.paint(p, barRect());
    }
    void mousePressEvent(MouseEvent& e) override {
        if (!isEnabled()) return;
        setFocus(); layoutBar();
        if (sb_.max > 0 && e.x >= barRect().x) { sb_.press(barRect(), e.y); update(); return; }
        posFromPoint(e.x, e.y, cl_, cc_);
        if (e.clicks >= 2) selectWord(); else if (!shiftDown_) { al_ = cl_; ac_ = cc_; }
        selecting_ = true; update();
    }
    void mouseMoveEvent(MouseEvent& e) override {
        if (sb_.dragging) { sb_.drag(barRect(), e.y); update(); return; }
        if (!selecting_) return;
        posFromPoint(e.x, e.y, cl_, cc_); ensureCaret(); update();
    }
    void mouseReleaseEvent(MouseEvent&) override { sb_.dragging = false; selecting_ = false; update(); }
    bool wheelEvent(WheelEvent& e) override { layoutBar(); if (sb_.max <= 0) return false; sb_.value -= e.dy * 3; sb_.clamp(); update(); return true; }
    void keyPressEvent(KeyEvent& e) override {
        if (!isEnabled()) return;
        shiftDown_ = e.shift;
        if (e.ctrl) {
            uint32_t c = e.ch | 0x20;
            if (c == 'a') selectAll(); else if (c == 'c') copy(); else if (c == 'x') cut(); else if (c == 'v') paste();
            update(); return;
        }
        int page = std::max(1, (height() - 6) / lineHeight() - 1);
        bool move = true;
        switch (e.key) {
        case Key_Left:  if (cc_ > 0) --cc_; else if (cl_ > 0) { --cl_; cc_ = lines_[cl_].length(); } break;
        case Key_Right: if (cc_ < lines_[cl_].length()) ++cc_; else if (cl_ < lineCount() - 1) { ++cl_; cc_ = 0; } break;
        case Key_Up:    if (cl_ > 0) { --cl_; cc_ = std::min(cc_, lines_[cl_].length()); } break;
        case Key_Down:  if (cl_ < lineCount() - 1) { ++cl_; cc_ = std::min(cc_, lines_[cl_].length()); } break;
        case Key_PageUp:   cl_ = std::max(0, cl_ - page); cc_ = std::min(cc_, lines_[cl_].length()); break;
        case Key_PageDown: cl_ = std::min(lineCount() - 1, cl_ + page); cc_ = std::min(cc_, lines_[cl_].length()); break;
        case Key_Home:  cc_ = 0; break;
        case Key_End:   cc_ = lines_[cl_].length(); break;
        default: move = false;
        }
        if (move) { if (!e.shift) { al_ = cl_; ac_ = cc_; } ensureCaret(); update(); return; }
        if (ro_) return;
        if (e.key == Key_Backspace) {
            if (hasSelection()) removeSelection();
            else if (cc_ > 0) { lines_[cl_] = lines_[cl_].left(cc_ - 1) + lines_[cl_].mid(cc_); --cc_; }
            else if (cl_ > 0) { cc_ = lines_[cl_ - 1].length(); lines_[cl_ - 1] = lines_[cl_ - 1] + lines_[cl_]; lines_.erase(lines_.begin() + cl_); --cl_; }
            else return;
        } else if (e.key == Key_Delete) {
            if (hasSelection()) removeSelection();
            else if (cc_ < lines_[cl_].length()) lines_[cl_] = lines_[cl_].left(cc_) + lines_[cl_].mid(cc_ + 1);
            else if (cl_ < lineCount() - 1) { lines_[cl_] = lines_[cl_] + lines_[cl_ + 1]; lines_.erase(lines_.begin() + cl_ + 1); }
            else return;
        } else if (e.key == Key_Enter) { removeSelection(); insertText("\n"); }
        else if (e.ch >= 32) { removeSelection(); insertText(String::fromCodepoint(e.ch)); }
        else return;
        al_ = cl_; ac_ = cc_; edited();
    }
    Signal<> textChanged;
private:
    std::vector<String> lines_;
    int cl_ = 0, cc_ = 0, al_ = 0, ac_ = 0, hscroll_ = 0;   // cursor + selection anchor (line, column)
    bool ro_ = false, selecting_ = false, shiftDown_ = false;
    ScrollBarState sb_;
    int textWidth() const { return width() - 8 - (sb_.max > 0 ? ScrollBarState::thickness() : 0); }
    Rect barRect() const { return Rect(width() - 1 - ScrollBarState::thickness(), 1, ScrollBarState::thickness(), height() - 2); }
    void layoutBar() { sb_.page = std::max(1, (height() - 6) / lineHeight()); sb_.max = lineCount() - sb_.page; sb_.clamp(); }
    void selRange(int& l0, int& c0, int& l1, int& c1) const {
        if (al_ < cl_ || (al_ == cl_ && ac_ <= cc_)) { l0 = al_; c0 = ac_; l1 = cl_; c1 = cc_; }
        else { l0 = cl_; c0 = cc_; l1 = al_; c1 = ac_; }
    }
    void removeSelection() {
        if (!hasSelection()) return;
        int l0, c0, l1, c1; selRange(l0, c0, l1, c1);
        lines_[l0] = lines_[l0].left(c0) + lines_[l1].mid(c1);
        lines_.erase(lines_.begin() + l0 + 1, lines_.begin() + l1 + 1);
        cl_ = al_ = l0; cc_ = ac_ = c0;
    }
    void insertText(const String& t) {
        StringList parts = t.split("\n", true);
        if (parts.empty()) return;
        String tail = lines_[cl_].mid(cc_);
        lines_[cl_] = lines_[cl_].left(cc_) + parts[0];
        for (size_t i = 1; i < parts.size(); ++i) lines_.insert(lines_.begin() + (++cl_), parts[i]);
        cc_ = lines_[cl_].length();
        lines_[cl_] = lines_[cl_] + tail;
    }
    void selectWord() {
        const String& s = lines_[cl_];
        auto word = [](uint32_t c) { return c == '_' || (c >= '0' && c <= '9') || ((c | 0x20) >= 'a' && (c | 0x20) <= 'z') || c >= 0x80; };
        int a = cc_, b = cc_;
        while (a > 0 && word(s.charAt(a - 1))) --a;
        while (b < s.length() && word(s.charAt(b))) ++b;
        al_ = cl_; ac_ = a; cc_ = b;
    }
    void posFromPoint(int x, int y, int& l, int& c) const {
        l = std::max(0, std::min(lineCount() - 1, sb_.value + (y - 3) / lineHeight()));
        const String& s = lines_[l]; int px = x - 4 + hscroll_; c = 0;
        for (int i = 1; i <= s.length(); ++i) {
            int w = Application::measureText(s.left(i)).w, wPrev = Application::measureText(s.left(i - 1)).w;
            if (px >= (w + wPrev) / 2) c = i; else break;
        }
    }
    void ensureCaret() {
        layoutBar();
        if (cl_ < sb_.value) sb_.value = cl_;
        else if (cl_ >= sb_.value + sb_.page) sb_.value = cl_ - sb_.page + 1;
        sb_.clamp();
        int cx = Application::measureText(lines_[cl_].left(cc_)).w, tw = std::max(20, textWidth());
        if (cx - hscroll_ > tw - 4) hscroll_ = cx - tw + 20;
        if (cx < hscroll_) hscroll_ = std::max(0, cx - 20);
    }
    void edited() { ensureCaret(); update(); textChanged.emit(); }
};

/* ---------------- TabWidget ---------------- */
class TabWidget : public Widget {
public:
    explicit TabWidget(Widget* parent = nullptr) : Widget(parent) { setFocusable(true); }
    int addTab(Widget* page, const String& title) {
        if (!page) return -1;
        addChild(page);
        tabs_.push_back({ page, title });
        if (cur_ < 0) cur_ = 0;
        sync(); return count() - 1;
    }
    void removeTab(int i) {
        if (i < 0 || i >= count()) return;
        tabs_.erase(tabs_.begin() + i);               // the page stays (the caller owns it again; it stays our child until deleted)
        if (cur_ >= count()) cur_ = count() - 1;
        sync(); currentChanged.emit(cur_);
    }
    int count() const { return (int)tabs_.size(); }
    int currentIndex() const { return cur_; }
    Widget* currentWidget() const { return cur_ >= 0 ? tabs_[cur_].page : nullptr; }
    Widget* widget(int i) const { return (i >= 0 && i < count()) ? tabs_[i].page : nullptr; }
    String tabText(int i) const { return (i >= 0 && i < count()) ? tabs_[i].title : String(); }
    void setTabText(int i, const String& t) { if (i >= 0 && i < count()) { tabs_[i].title = t; update(); } }
    void setCurrentIndex(int i) { if (i < 0 || i >= count() || i == cur_) return; cur_ = i; sync(); currentChanged.emit(cur_); }
    int barHeight() const { return Application::fontHeight() + 12; }
    Size sizeHint() const override {
        Size s(120, 60);
        for (auto& t : tabs_) { Size h = t.page->sizeHint(); s.w = std::max(s.w, h.w + 4); s.h = std::max(s.h, h.h + barHeight() + 4); }
        return s;
    }
    void resizeEvent() override { sync(); }
    void paintEvent(Painter& p) override {
        Theme* T = theme();
        int bh = barHeight();
        p.setBrush(T->window); p.fillRect(Rect(0, bh, width(), height() - bh));   // like a window: widgets look the same inside a tab
        p.setPen(T->border); p.drawRect(Rect(0, bh - 1, width(), height() - bh + 1));
        for (int i = 0; i < count(); ++i) {
            Rect r = tabRect(i);
            bool on = i == cur_;
            p.setBrush(on ? T->window : T->button); p.fillRect(Rect(r.x, r.y + (on ? 0 : 2), r.w, r.h - (on ? -1 : 2)));
            p.setPen(T->border);
            p.drawLine(r.x, r.y + (on ? 0 : 2), r.x + r.w - 1, r.y + (on ? 0 : 2));
            p.drawLine(r.x, r.y + (on ? 0 : 2), r.x, r.y + r.h - 1); p.drawLine(r.x + r.w - 1, r.y + (on ? 0 : 2), r.x + r.w - 1, r.y + r.h - 1);
            if (on && hasFocus()) { p.setPen(T->accent); p.drawLine(r.x + 1, r.y + 1, r.x + r.w - 2, r.y + 1); }
            p.setPen(isEnabled() ? T->text : T->disabledText);
            p.drawText(Rect(r.x, r.y + (on ? 0 : 2), r.w, r.h - (on ? 0 : 2)), AlignHCenter | AlignVCenter, tabs_[i].title);
        }
    }
    void mousePressEvent(MouseEvent& e) override {
        if (!isEnabled()) return;
        for (int i = 0; i < count(); ++i) { Rect r = tabRect(i); if (e.x >= r.x && e.x < r.x + r.w && e.y >= r.y && e.y < r.y + r.h) { setFocus(); setCurrentIndex(i); return; } }
    }
    void keyPressEvent(KeyEvent& e) override {
        if (e.key == Key_Left && cur_ > 0) setCurrentIndex(cur_ - 1);
        else if (e.key == Key_Right && cur_ < count() - 1) setCurrentIndex(cur_ + 1);
    }
    Rect tabRect(int i) const {
        int x = 2;
        for (int k = 0; k < i; ++k) x += Application::measureText(tabs_[k].title).w + 24;
        return Rect(x, 2, Application::measureText(tabs_[i].title).w + 24, barHeight() - 2);
    }
    Signal<int> currentChanged;
private:
    struct Tab { Widget* page; String title; };
    std::vector<Tab> tabs_;
    int cur_ = -1;
    void sync() {
        int bh = barHeight();
        for (int i = 0; i < count(); ++i) {
            Widget* w = tabs_[i].page;
            w->setGeometry(2, bh + 1, std::max(0, width() - 4), std::max(0, height() - bh - 3));
            if (i == cur_) w->show(); else w->hide();
        }
        update();
    }
};

/* ---------------- GroupBox ---------------- */
class GroupBox : public Widget {
public:
    explicit GroupBox(const String& title = String(), Widget* parent = nullptr) : Widget(parent), title_(title) {}
    void setTitle(const String& t) { title_ = t; update(); }
    String title() const { return title_; }
    Rect contentsRect() const override { int t = Application::fontHeight() + 2; return Rect(2, t, std::max(0, width() - 4), std::max(0, height() - t - 2)); }
    Size sizeHint() const override {
        Size s = layout() ? layout()->sizeHint() : Size(120, 40);
        return Size(std::max(s.w + 4, Application::measureText(title_).w + 24), s.h + Application::fontHeight() + 4);
    }
    void paintEvent(Painter& p) override {
        Theme* T = theme();
        int fh = Application::fontHeight(), top = fh / 2;
        p.setPen(T->border); p.drawRect(Rect(0, top, width(), height() - top));
        if (!title_.isEmpty()) {
            int tw = Application::measureText(title_).w;
            p.fillRect(Rect(8, 0, tw + 8, fh), T->window);
            p.setPen(isEnabled() ? T->text : T->disabledText);
            p.drawText(12, 0, title_);
        }
    }
private:
    String title_;
};

/* ---------------- ScrollArea ----------------
   Shows a bigger widget through a window with scroll bars: setWidget(content). With setWidgetResizable(true)
   (default) the content is stretched to at least the visible size; its size hint decides how big it gets. */
class ScrollArea : public Widget {
public:
    explicit ScrollArea(Widget* parent = nullptr) : Widget(parent) { addChild(&view_); view_.area = this; }
    ~ScrollArea() override { if (content_) { view_.removeChild(content_); delete content_; content_ = nullptr; } removeChild(&view_); }
    void setWidget(Widget* w) {
        if (content_ == w) return;
        if (content_) { view_.removeChild(content_); delete content_; }
        content_ = w;
        if (w) view_.addChild(w);
        vs_.value = hs_.value = 0; sync();
    }
    Widget* widget() const { return content_; }
    Widget* takeWidget() { Widget* w = content_; if (w) view_.removeChild(w); content_ = nullptr; sync(); return w; }
    void setWidgetResizable(bool r) { resizable_ = r; sync(); }
    void scrollTo(int x, int y) { hs_.value = x; vs_.value = y; sync(); }
    int scrollX() const { return hs_.value; } int scrollY() const { return vs_.value; }
    void ensureVisible(int x, int y, int margin = 20) {   // content coordinates
        Rect v = view_.rect();
        if (y - margin < vs_.value) vs_.value = y - margin; else if (y + margin > vs_.value + v.h) vs_.value = y + margin - v.h;
        if (x - margin < hs_.value) hs_.value = x - margin; else if (x + margin > hs_.value + v.w) hs_.value = x + margin - v.w;
        sync();
    }
    Size sizeHint() const override { return Size(240, 160); }
    void resizeEvent() override { sync(); }
    void paintEvent(Painter& p) override {
        Theme* T = theme();
        p.setPen(T->border); p.drawRect(rect());
        int t = ScrollBarState::thickness();
        if (vs_.max > 0) vs_.paint(p, vBar());
        if (hs_.max > 0) {                       // horizontal bar: the same state, drawn sideways
            Rect hb = hBar(); p.fillRect(hb, T->window);
            Rect tr = hs_.thumb(Rect(hb.y, hb.x, hb.h, hb.w));
            p.fillRect(Rect(tr.y, hb.y + 2, tr.h, hb.h - 4), hs_.dragging ? T->border : T->track);
        }
        if (vs_.max > 0 && hs_.max > 0) p.fillRect(Rect(width() - 1 - t, height() - 1 - t, t, t), T->window);
    }
    void mousePressEvent(MouseEvent& e) override {
        if (vs_.max > 0 && e.x >= vBar().x && e.y < vBar().y + vBar().h) { vs_.press(vBar(), e.y); sync(); return; }
        if (hs_.max > 0 && e.y >= hBar().y) { Rect hb = hBar(); hs_.press(Rect(hb.y, hb.x, hb.h, hb.w), e.x); sync(); }
    }
    void mouseMoveEvent(MouseEvent& e) override {
        if (vs_.dragging) { vs_.drag(vBar(), e.y); sync(); }
        else if (hs_.dragging) { Rect hb = hBar(); hs_.drag(Rect(hb.y, hb.x, hb.h, hb.w), e.x); sync(); }
    }
    void mouseReleaseEvent(MouseEvent&) override { vs_.dragging = hs_.dragging = false; update(); }
    bool wheelEvent(WheelEvent& e) override {
        int step = Application::fontHeight() * 3;
        bool used = false;
        if (e.dy && vs_.max > 0) { vs_.value -= e.dy * step; used = true; }
        if (e.dx && hs_.max > 0) { hs_.value -= e.dx * step; used = true; }
        if (used) sync();
        return used;
    }
private:
    struct View : public Widget {                 // the clipping window the content moves in
        ScrollArea* area = nullptr;
        bool wheelEvent(WheelEvent& e) override { return area->wheelEvent(e); }
        void paintEvent(Painter& p) override { p.fillRect(rect(), theme()->window); }
    };
    View view_;
    Widget* content_ = nullptr;
    bool resizable_ = true;
    ScrollBarState vs_, hs_;
    Rect vBar() const { int t = ScrollBarState::thickness(); return Rect(width() - 1 - t, 1, t, height() - 2 - (hs_.max > 0 ? t : 0)); }
    Rect hBar() const { int t = ScrollBarState::thickness(); return Rect(1, height() - 1 - t, width() - 2 - (vs_.max > 0 ? t : 0), t); }
    void sync() {
        int t = ScrollBarState::thickness();
        int cw = 0, ch = 0;
        if (content_) {
            Size hint = content_->sizeHint(), mn = content_->minimumSize();
            cw = resizable_ ? std::max(hint.w, mn.w) : content_->width();
            ch = resizable_ ? std::max(hint.h, mn.h) : content_->height();
        }
        int vw = width() - 2, vh = height() - 2;
        bool needV = ch > vh, needH = cw > vw - (needV ? t : 0);
        if (needH && !needV) needV = ch > vh - t;
        vw -= needV ? t : 0; vh -= needH ? t : 0;
        vw = std::max(0, vw); vh = std::max(0, vh);
        vs_.page = std::max(1, vh); vs_.max = needV ? ch - vh : 0; vs_.clamp();
        hs_.page = std::max(1, vw); hs_.max = needH ? cw - vw : 0; hs_.clamp();
        view_.setGeometry(1, 1, vw, vh);
        if (content_) {
            if (resizable_) content_->resize(std::max(cw, vw), std::max(ch, vh));
            content_->move(-hs_.value, -vs_.value);
        }
        update();
    }
};

/* ---------------- GridLayout ---------------- */
class GridLayout : public Layout {
public:
    explicit GridLayout(int spacing = 6) : Layout(spacing) {}
    bool addWidget(Widget* w, int row, int col, int rowSpan = 1, int colSpan = 1) {
        if (!w || row < 0 || col < 0) return false;
        if (!Layout::addWidget(w)) return false;
        cells_[w] = Cell{ row, col, std::max(1, rowSpan), std::max(1, colSpan) };
        reapply(); return true;
    }
    void setColumnStretch(int c, int s) { if (c >= 0) { colStretch_[c] = clampStretch(s); reapply(); } }
    void setRowStretch(int r, int s) { if (r >= 0) { rowStretch_[r] = clampStretch(s); reapply(); } }
    void setColumnMinimumWidth(int c, int w) { if (c >= 0) { colMin_[c] = std::max(0, w); reapply(); } }
    bool horizontal() const override { return false; }
    int rowCount() const { int n = 0; for (auto& kv : cells_) if (present(kv.first)) n = std::max(n, kv.second.r + kv.second.rs); return n; }
    int columnCount() const { int n = 0; for (auto& kv : cells_) if (present(kv.first)) n = std::max(n, kv.second.c + kv.second.cs); return n; }
    Size sizeHint() const override {
        std::vector<int> cw, rh; hints(cw, rh);
        int w = 2 * margin_, h = 2 * margin_;
        for (size_t i = 0; i < cw.size(); ++i) w += cw[i] + (i ? spacing_ : 0);
        for (size_t i = 0; i < rh.size(); ++i) h += rh[i] + (i ? spacing_ : 0);
        return Size(w, h);
    }
    void apply(const Rect& area) override {
        Rect a = area.adjusted(margin_, margin_, -margin_, -margin_);
        std::vector<int> cw, rh; hints(cw, rh);
        int nc = (int)cw.size(), nr = (int)rh.size();
        if (nc == 0 || nr == 0 || a.w <= 0 || a.h <= 0) return;
        spread(cw, a.w - spacing_ * (nc - 1), colStretch_);
        spread(rh, a.h - spacing_ * (nr - 1), rowStretch_);
        std::vector<int> cx(nc + 1), ry(nr + 1);
        cx[0] = a.x; for (int i = 0; i < nc; ++i) cx[i + 1] = cx[i] + cw[i] + spacing_;
        ry[0] = a.y; for (int i = 0; i < nr; ++i) ry[i + 1] = ry[i] + rh[i] + spacing_;
        for (auto& kv : cells_) {
            if (!present(kv.first) || kv.first->isHidden()) continue;
            const Cell& c = kv.second;
            int c1 = std::min(nc, c.c + c.cs), r1 = std::min(nr, c.r + c.rs);
            kv.first->setGeometry(cx[c.c], ry[c.r], cx[c1] - cx[c.c] - spacing_, ry[r1] - ry[c.r] - spacing_);
        }
    }
private:
    struct Cell { int r, c, rs, cs; };
    std::map<Widget*, Cell> cells_;
    std::map<int, int> colStretch_, rowStretch_, colMin_;
    bool present(Widget* w) const { for (auto& it : items_) if (it.w == w) return true; return false; }   // removeWidget() takes it out
    void hints(std::vector<int>& cw, std::vector<int>& rh) const {
        cw.assign(columnCount(), 0); rh.assign(rowCount(), 0);
        for (auto& kv : colMin_) if (kv.first < (int)cw.size()) cw[kv.first] = kv.second;
        for (int pass = 0; pass < 2; ++pass)        // single cells first, then spans only add what is missing
            for (auto& kv : cells_) {
                if (!present(kv.first) || kv.first->isHidden()) continue;
                const Cell& c = kv.second;
                if ((pass == 0) != (c.cs == 1 && c.rs == 1)) continue;
                Size s = kv.first->sizeHint(), m = kv.first->minimumSize();
                int w = std::max(s.w, m.w), h = std::max(s.h, m.h);
                int haveW = spacing_ * (c.cs - 1), haveH = spacing_ * (c.rs - 1);
                for (int i = 0; i < c.cs; ++i) haveW += cw[c.c + i];
                for (int i = 0; i < c.rs; ++i) haveH += rh[c.r + i];
                if (w > haveW) cw[c.c + c.cs - 1] += w - haveW;
                if (h > haveH) rh[c.r + c.rs - 1] += h - haveH;
            }
    }
    static void spread(std::vector<int>& v, int avail, const std::map<int, int>& stretch) {
        long long total = 0, st = 0; for (int x : v) total += x;
        for (size_t i = 0; i < v.size(); ++i) { auto it = stretch.find((int)i); st += it == stretch.end() ? 0 : it->second; }
        long long extra = avail - total;
        if (extra > 0) {
            long long given = 0, seen = 0;
            for (size_t i = 0; i < v.size(); ++i) {
                auto it = stretch.find((int)i); int s = it == stretch.end() ? 0 : it->second;
                if (st > 0) { if (s <= 0) continue; seen += s; long long share = extra * seen / st - given; given += share; v[i] += (int)share; }
                else { long long share = extra * (long long)(i + 1) / (long long)v.size() - given; given += share; v[i] += (int)share; }   // no stretch: share it out
            }
        } else if (extra < 0 && total > 0) {
            for (int& x : v) x = (int)std::max(0LL, x + extra * x / total);
        }
    }
};

/* ---------------- menus ----------------
   MenuBar (a row at the top of a window) holds Menus; a Menu is a list of Actions that opens as an overlay.
   Menu::popup(anchor, x, y) opens one anywhere (context menus). An action's shortcut ("Ctrl+S") works while
   its window has the keyboard. */
class Action {
public:
    explicit Action(const String& text = String(), const String& shortcut = String()) : text(text), shortcut(shortcut) {}
    String text, shortcut;
    bool enabled = true, checkable = false, checked = false, separator = false;
    Signal<> triggered;
    void trigger() { if (!enabled) return; if (checkable) checked = !checked; triggered.emit(); }
    bool matches(const KeyEvent& e) const {      // "Ctrl+S" / "Ctrl+Shift+N"
        if (shortcut.isEmpty() || !e.ctrl) return false;
        String s = shortcut.toLower();
        if (!s.startsWith("ctrl+") && !s.startsWith("cmd+")) return false;
        bool wantShift = s.contains("shift+");
        String key = s.mid(s.lastIndexOf("+") + 1);
        return key.length() == 1 && key.charAt(0) == (e.ch | 0x20) && wantShift == e.shift;
    }
};

class Menu : public Widget {
public:
    explicit Menu(const String& title = String()) : title_(title) { setFocusable(true); setMouseTracking(true); }
    ~Menu() override { if (Application::instance() && Application::instance()->popupWidget() == this) Application::instance()->closePopup(); for (Action* a : owned_) delete a; }
    Action* addAction(const String& text, const String& shortcut = String()) { Action* a = new Action(text, shortcut); owned_.push_back(a); actions_.push_back(a); return a; }
    Action* addAction(const String& text, std::function<void()> fn, const String& shortcut = String()) { Action* a = addAction(text, shortcut); a->triggered.connect(std::move(fn)); return a; }
    void addSeparator() { Action* a = addAction(String()); a->separator = true; }
    const std::vector<Action*>& actions() const { return actions_; }
    String title() const { return title_; }
    void setTitle(const String& t) { title_ = t; }
    int itemHeight(const Action* a) const { return a->separator ? 7 : Application::fontHeight() + 8; }
    Size sizeHint() const override {
        int w = 120, h = 4;
        for (Action* a : actions_) {
            h += itemHeight(a);
            if (!a->separator) w = std::max(w, Application::measureText(a->text).w + Application::measureText(a->shortcut).w + 60);
        }
        return Size(w, h);
    }
    void popup(Widget* anchor, int x, int y) {   // x, y in the anchor's coordinates
        if (!anchor || !Application::instance()) return;
        Widget* top = anchor->topLevel();
        Point at = anchor->posInWindow();
        Size s = sizeHint();
        int px = std::max(0, std::min(at.x + x, top->width() - s.w)), py = at.y + y;
        if (py + s.h > top->height()) py = std::max(0, std::min(at.y + y - s.h, top->height() - s.h));
        setGeometry(px, py, std::min(s.w, top->width()), std::min(s.h, top->height()));
        hover_ = -1;
        Application::instance()->openPopup(this, anchor);
        aboutToShow.emit();
    }
    void close() { if (Application::instance() && Application::instance()->popupWidget() == this) Application::instance()->closePopup(); }
    void paintEvent(Painter& p) override {
        Theme* T = theme();
        p.setBrush(T->panel); p.fillRect(rect());
        p.setPen(T->border); p.drawRect(rect());
        int y = 2;
        for (int i = 0; i < (int)actions_.size(); ++i) {
            Action* a = actions_[i]; int h = itemHeight(a);
            if (a->separator) { p.setPen(T->track); p.drawLine(6, y + 3, width() - 7, y + 3); y += h; continue; }
            bool hot = i == hover_ && a->enabled;
            if (hot) p.fillRect(Rect(2, y, width() - 4, h), T->accent);
            Color c = !a->enabled ? T->disabledText : hot ? Color(255, 255, 255) : T->text;
            p.setPen(c);
            if (a->checkable && a->checked) { p.drawLine(8, y + h / 2, 11, y + h / 2 + 3); p.drawLine(11, y + h / 2 + 3, 16, y + h / 2 - 3); }
            int ty = y + (h - Application::fontHeight()) / 2;
            p.drawText(22, ty, a->text);
            if (!a->shortcut.isEmpty()) p.drawText(width() - 10 - Application::measureText(a->shortcut).w, ty, a->shortcut);
            y += h;
        }
    }
    void mouseMoveEvent(MouseEvent& e) override { int i = indexAt(e.y); if (i != hover_) { hover_ = i; update(); } }
    void enterEvent() override {}
    void mouseReleaseEvent(MouseEvent& e) override {
        if (e.x < 0 || e.y < 0 || e.x >= width() || e.y >= height()) return;
        int i = indexAt(e.y); if (i >= 0) activate(i);
    }
    void keyPressEvent(KeyEvent& e) override {
        int n = (int)actions_.size();
        if (e.key == Key_Escape) { close(); return; }
        if (e.key == Key_Down || e.key == Key_Up) {
            for (int k = 0; k < n; ++k) {
                hover_ = e.key == Key_Down ? (hover_ + 1 + n) % n : (hover_ - 1 + n) % n;
                if (hover_ >= 0 && !actions_[hover_]->separator && actions_[hover_]->enabled) break;
            }
            update(); return;
        }
        if (e.key == Key_Enter && hover_ >= 0) { activate(hover_); return; }
        if ((e.key == Key_Left || e.key == Key_Right) && stepFn_) stepFn_(e.key == Key_Right ? 1 : -1);
    }
    Signal<> aboutToShow;
private:
    friend class MenuBar;
    std::function<void(int)> stepFn_;      // Left / Right: the neighbour menu of the menu bar
    String title_;
    std::vector<Action*> actions_, owned_;
    int hover_ = -1;
    int indexAt(int y) const { int yy = 2; for (int i = 0; i < (int)actions_.size(); ++i) { int h = itemHeight(actions_[i]); if (y >= yy && y < yy + h) return actions_[i]->separator ? -1 : i; yy += h; } return -1; }
    void activate(int i) { Action* a = actions_[i]; if (!a->enabled || a->separator) return; close(); a->trigger(); }
};

class MenuBar : public Widget {
public:
    explicit MenuBar(Widget* parent = nullptr) : Widget(parent) { bars().push_back(this); setMouseTracking(true); }
    ~MenuBar() override { auto& b = bars(); b.erase(std::remove(b.begin(), b.end(), this), b.end()); for (Menu* m : menus_) delete m; }
    Menu* addMenu(const String& title) { Menu* m = new Menu(title); m->stepFn_ = [this, m](int d) { stepMenu(m, d); }; menus_.push_back(m); updateGeometry(); return m; }
    const std::vector<Menu*>& menus() const { return menus_; }
    Size sizeHint() const override { return Size(200, Application::fontHeight() + 10); }
    void paintEvent(Painter& p) override {
        Theme* T = theme();
        p.setBrush(T->button); p.fillRect(rect());
        p.setPen(T->border); p.drawLine(0, height() - 1, width() - 1, height() - 1);
        for (int i = 0; i < (int)menus_.size(); ++i) {
            Rect r = titleRect(i);
            bool open = Application::instance() && Application::instance()->popupWidget() == menus_[i];
            if (open || i == hover_) p.fillRect(r, open ? T->accent : T->buttonHover);
            p.setPen(open ? Color(255, 255, 255) : T->text);
            p.drawText(r, AlignHCenter | AlignVCenter, menus_[i]->title());
        }
    }
    void mousePressEvent(MouseEvent& e) override { int i = indexAt(e.x); if (i >= 0) openMenu(i); }
    void mouseMoveEvent(MouseEvent& e) override { int i = indexAt(e.x); if (i != hover_) { hover_ = i; update(); } }
    void leaveEvent() override { hover_ = -1; update(); }
    void openMenu(int i) {
        if (i < 0 || i >= (int)menus_.size()) return;
        Rect r = titleRect(i);
        menus_[i]->popup(this, r.x, height());
        update();
    }
    void stepMenu(Menu* from, int d) {
        for (int i = 0; i < (int)menus_.size(); ++i) if (menus_[i] == from) { openMenu((i + d + (int)menus_.size()) % (int)menus_.size()); return; }
    }
    // shortcuts: an action of a menu bar in this window
    static bool dispatchShortcut(Widget* top, const KeyEvent& e) {
        for (MenuBar* b : bars()) {
            if (b->topLevel() != top || !b->isVisible()) continue;
            for (Menu* m : b->menus_) for (Action* a : m->actions()) if (a->enabled && !a->separator && a->matches(e)) { a->trigger(); return true; }
        }
        return false;
    }
private:
    std::vector<Menu*> menus_;
    int hover_ = -1;
    static std::vector<MenuBar*>& bars() { static std::vector<MenuBar*> v; return v; }
    Rect titleRect(int i) const { int x = 2; for (int k = 0; k < i; ++k) x += Application::measureText(menus_[k]->title()).w + 20; return Rect(x, 1, Application::measureText(menus_[i]->title()).w + 20, height() - 3); }
    int indexAt(int x) const { for (int i = 0; i < (int)menus_.size(); ++i) { Rect r = titleRect(i); if (x >= r.x && x < r.x + r.w) return i; } return -1; }
};
inline bool mqDispatchShortcut(Widget* top, const KeyEvent& e) { return MenuBar::dispatchShortcut(top, e); }

/* ================= 12c. native render areas: RenderView (SDL / your own drawing) and GLWidget ================= */

/* RenderView: a real OS window inside the miniqt window, where SDL, OpenGL, a video player... can draw.
     nativeWindow()  the handle: the X11 Window on Linux, the NSView* on macOS (0 until the window is shown)
     signals: nativeCreated (the handle exists - e.g. call SDL_CreateWindowFrom here), resized(w, h) in pixels,
              exposed (the area needs a redraw)
   It follows the layout (moves / resizes / hides with its tab like any widget). Without anything drawing into
   it, it is black and mouse clicks go to the RenderView like to any widget. Once SDL takes it over, SDL gets
   its mouse and keyboard events.
   Note: a native window can't be partly clipped by miniqt, so don't put a RenderView inside a ScrollArea. */
class RenderView : public Widget {
public:
    explicit RenderView(Widget* parent = nullptr) : Widget(parent), alive_(std::make_shared<bool>(true)) { all().push_back(this); }
    ~RenderView() override {
        *alive_ = false;
        auto& a = all(); a.erase(std::remove(a.begin(), a.end(), this), a.end());
        if (child_) { platformChildDestroy(child_); child_ = nullptr; }
    }
    uintptr_t nativeWindow() {
        if (!child_ || platformChildDead(child_)) sync();
        return (child_ && !platformChildDead(child_)) ? platformChildHandle(child_) : 0;
    }
    Size pixelSize() const { return child_ ? platformChildPixelSize(child_, Size(width(), height())) : Size(width(), height()); }
    Size sizeHint() const override { return Size(320, 240); }
    void paintEvent(Painter& p) override { p.fillRect(rect(), Color(0, 0, 0)); }   // only seen before the native window exists
    Signal<> nativeCreated;
    Signal<int, int> resized;
    Signal<> exposed;
protected:
    virtual int nativeKind() const { return 0; }
    virtual void handleCreated() { nativeCreated.emit(); }
    virtual void handleResized(int w, int h) { resized.emit(w, h); }
    virtual void handleExposed() { exposed.emit(); }
    void* child_ = nullptr;
    std::shared_ptr<bool> alive_;
    void sync() {
        if (child_ && platformChildDead(child_)) { platformChildDestroy(child_); child_ = nullptr; }   // its window was closed
        Widget* top = topLevel();
        if (!top->nativeHandle()) return;
        bool vis = isVisible() && width() > 0 && height() > 0;
        bool created = false;
        if (!child_) {
            if (!vis) return;
            child_ = platformChildCreate(top, nativeKind(), this);
            if (!child_) return;
            created = true; placedOk_ = false; sized_ = Size(-1, -1);
        }
        Point p = posInWindow();
        Rect r(p.x, p.y, width(), height());
        if (!placedOk_ || r.x != placed_.x || r.y != placed_.y || r.w != placed_.w || r.h != placed_.h || vis != placedVis_) {
            platformChildPlace(child_, r, vis);
            placed_ = r; placedVis_ = vis; placedOk_ = true;
        }
        std::shared_ptr<bool> alive = alive_;
        if (created) { handleCreated(); if (!*alive || !child_) return; }
        if (vis && (sized_.w != width() || sized_.h != height())) {
            sized_ = Size(width(), height());
            Size px = pixelSize();
            handleResized(px.w, px.h);
        }
    }
private:
    friend void mqSyncNativeChildren(Widget*);
    friend void mqChildExposed(void*);
    Rect placed_;
    bool placedOk_ = false, placedVis_ = false;
    Size sized_ = Size(-1, -1);
    static std::vector<RenderView*>& all() { static std::vector<RenderView*> v; return v; }
};

// called by the backends just before a window is painted: create / move / show / hide the native areas
void mqSyncNativeChildren(Widget* top) {
    std::vector<RenderView*> list = RenderView::all();          // a slot may create or delete views
    for (RenderView* v : list) {
        auto& a = RenderView::all();
        if (std::find(a.begin(), a.end(), v) == a.end()) continue;
        if (v->topLevel() == top) v->sync();
    }
}
void mqChildExposed(void* owner) {
    auto& a = RenderView::all();
    RenderView* v = (RenderView*)owner;
    if (std::find(a.begin(), a.end(), v) != a.end()) v->handleExposed();
}

#ifdef MINIQT_OPENGL
/* GLWidget: like QOpenGLWidget. Subclass it and override initializeGL / resizeGL / paintGL; call update()
   to have it redrawn (e.g. from a Timer for animation). The OpenGL context is current inside those three.
   Build with -DMINIQT_OPENGL and -lGL (Linux) / -framework OpenGL (macOS). Legacy (compatibility) OpenGL. */
class GLWidget : public RenderView {
public:
    explicit GLWidget(Widget* parent = nullptr) : RenderView(parent) {}
    void update() { requestRender(); }                  // redraw soon (several calls = one frame)
    bool makeCurrent() { return child_ && !platformChildDead(child_) && platformGLMakeCurrent(child_); }
    void doneCurrent() { if (child_) platformGLDoneCurrent(child_); }
    bool isValid() const { return child_ && !platformChildDead(child_) && inited_; }
    int frameCount() const { return frames_; }          // frames drawn so far
    Signal<> frameSwapped;
protected:
    virtual void initializeGL() {}
    virtual void resizeGL(int w, int h) { (void)w; (void)h; }
    virtual void paintGL() {}
    int nativeKind() const override { return 1; }
    void handleCreated() override { inited_ = false; RenderView::handleCreated(); requestRender(); }   // a new context: initializeGL again
    void handleResized(int w, int h) override { resizePending_ = true; RenderView::handleResized(w, h); requestRender(); }
    void handleExposed() override { RenderView::handleExposed(); requestRender(); }
private:
    bool inited_ = false, resizePending_ = false, pending_ = false;
    int frames_ = 0;
    void requestRender() {
        if (pending_) return;
        pending_ = true;
        std::shared_ptr<bool> alive = alive_;
        Application::post([this, alive] { if (!*alive) return; pending_ = false; render(); });
    }
    void render() {
        if (!child_ || platformChildDead(child_) || !isVisible()) return;
        // another GL user in the program (SDL's renderer, a 2nd toolkit) may have its context current and
        // assume it stays current: put it back after drawing, or its next frame lands in this widget
        void* saved = platformGLSaveCurrent();
        if (!platformGLMakeCurrent(child_)) { platformGLRestoreCurrent(saved); return; }
        if (!inited_) { inited_ = true; initializeGL(); resizePending_ = true; }
        if (resizePending_) { resizePending_ = false; Size px = pixelSize(); resizeGL(px.w, px.h); }
        paintGL();
        platformGLSwap(child_);
        platformGLRestoreCurrent(saved);
        ++frames_;
        frameSwapped.emit();
    }
};
#endif

namespace MessageBox {

inline void show(const String& title, const String& text) {
    Application* app = Application::instance();
    if (!app) return;
    Widget box;
    box.setWindowTitle(title);
    box.resize(400, 150);
    auto* v = new VBoxLayout(8);
    v->setMargins(12);
    box.setLayout(v);
    auto* msg = new Label(text);
    msg->setWordWrap(true);
    v->addWidget(msg, 1);
    auto* row = new HBoxLayout(8);
    row->addStretch(1);
    auto* ok = new PushButton("OK");
    row->addWidget(ok);
    v->addLayout(row);

    bool done = false;
    ok->clicked.connect([&] { done = true; box.hide(); });
    box.show();
    ok->setFocus();                       // Enter / Space closes it
    app->pushModal(&box);                 // other windows ignore clicks/keys until it closes
    while (!done && !app->quitting()) {
        app->execStep();
        if (!box.isVisible()) break;
    }
    app->popModal(&box);
}

} // namespace MessageBox

/* ================= 14. shared Application logic ================= */

Application* Application::g_app_ = nullptr;

void Application::registerTop(Widget* w) {
    if (std::find(tops_.begin(), tops_.end(), w) == tops_.end()) tops_.push_back(w);
}

int Application::visibleTopCount() const {
    int n = 0;
    for (auto t : tops_) if (t->isVisible()) ++n;
    return n;
}

inline std::mutex& mqPostMutex() { static std::mutex m; return m; }
inline std::deque<std::function<void()>>& mqPostQueue() { static std::deque<std::function<void()>> q; return q; }
void Application::post(std::function<void()> f) {
    if (!f) return;
    { std::lock_guard<std::mutex> g(mqPostMutex()); mqPostQueue().push_back(std::move(f)); }
    platformWake();
}
void Application::runPosted() {
    for (;;) {
        std::function<void()> f;
        { std::lock_guard<std::mutex> g(mqPostMutex()); if (mqPostQueue().empty()) return; f = std::move(mqPostQueue().front()); mqPostQueue().pop_front(); }
        f();
    }
}
inline bool mqHavePosted() { std::lock_guard<std::mutex> g(mqPostMutex()); return !mqPostQueue().empty(); }
void Application::setClipboardText(const String& t) { platformSetClipboard(t); }
String Application::clipboardText() { return platformGetClipboard(); }
void Application::openPopup(Widget* p, Widget* owner) {
    if (!p || !owner) return;
    if (popup_ && popup_ != p) closePopup();
    Widget* top = owner->topLevel();
    if (p->parentWidget()) p->parentWidget()->removeChild(p);
    top->addChild(p);                              // the last child: painted on top, hit first
    p->show();
    popup_ = p; popupOwner_ = owner;
    setFocus(p);
    top->update();
}
void Application::closePopup(bool giveFocusBack) {
    Widget* p = popup_; if (!p) return;
    Widget* owner = popupOwner_;
    popup_ = popupOwner_ = nullptr;
    Widget* top = p->topLevel();
    if (focus_ == p) focus_ = nullptr;
    if (hovered_ == p) hovered_ = nullptr;
    if (pressed_ == p) pressed_ = nullptr;
    if (lastPressW_ == p) lastPressW_ = nullptr;
    p->hide();
    if (p->parentWidget()) p->parentWidget()->removeChild(p);
    if (giveFocusBack && owner && owner->isFocusable()) setFocus(owner);
    if (top && top != p) top->update();
}

void Application::forgetWidget(Widget* w) {
    if (popup_ && (w == popup_ || w == popupOwner_ || popup_->topLevel() == w)) closePopup(false);   // a popup never outlives its owner / window
    if (lastPressW_ == w) lastPressW_ = nullptr;
    if (focus_ == w) focus_ = nullptr;
    if (pressed_ == w) pressed_ = nullptr;
    if (hovered_ == w) hovered_ = nullptr;
    tops_.erase(std::remove(tops_.begin(), tops_.end(), w), tops_.end());
#ifndef __APPLE__
    for (auto it = wins_.begin(); it != wins_.end(); ++it)
        if (it->second == w) { wins_.erase(it); break; }
#endif
}

void Application::setFocus(Widget* w) {
    if (focus_ == w) return;
    Widget* old = focus_;
    focus_ = w;
    if (old) { old->focusOutEvent(); old->update(); }
    if (w)   { w->focusInEvent();  w->update(); }
}

void Application::collectFocusable(Widget* w, std::vector<Widget*>& out) {
    if (!w->isVisible() || !w->isEnabled()) return;
    if (w->isFocusable()) out.push_back(w);
    for (auto c : w->children()) collectFocusable(c, out);
}

void Application::focusNext(Widget* top, bool forward) {
    std::vector<Widget*> list;
    collectFocusable(top, list);
    if (list.empty()) return;
    int idx = -1;
    for (size_t i = 0; i < list.size(); ++i) if (list[i] == focus_) idx = (int)i;
    int n = (int)list.size();
    idx = forward ? (idx + 1) % n : (idx - 1 + n) % n;
    setFocus(list[idx]);
}

void Application::deliverPress(Widget* top, int x, int y, int button) {
    if (blockedByModal(top)) return;
    if (popup_ && popup_->topLevel() == top && !insidePopup(top, x, y)) {   // a click outside an open popup only closes it
        closePopup(); pressed_ = nullptr; return;
    }
    Point lp;
    Widget* w = top->childAt(x, y, &lp);
    if (!w) { pressed_ = nullptr; return; }
    if (w->isFocusable()) setFocus(w);
    pressed_ = w;
    MouseEvent me; me.x = lp.x; me.y = lp.y; me.button = button;
    long long now = nowMs();
    bool dbl = w == lastPressW_ && button == 1 && now - lastPressMs_ < 400 && std::abs(x - lastPressX_) < 5 && std::abs(y - lastPressY_) < 5;
    me.clicks = dbl ? 2 : 1;
    lastPressMs_ = dbl ? 0 : now; lastPressW_ = w; lastPressX_ = x; lastPressY_ = y;
    w->mousePressEvent(me);
}

void Application::deliverWheel(Widget* top, int x, int y, int dx, int dy, bool shift) {
    if (blockedByModal(top)) return;
    if (popup_ && popup_->topLevel() == top && !insidePopup(top, x, y)) { closePopup(); return; }
    if (shift && dx == 0) { dx = dy; dy = 0; }               // Shift + wheel scrolls sideways
    Point lp;
    for (Widget* w = top->childAt(x, y, &lp); w; w = w->parentWidget()) {   // the deepest widget first, then its parents
        if (!w->isEnabled()) continue;
        Point b = w->posInWindow();
        WheelEvent we; we.x = x - b.x; we.y = y - b.y; we.dx = dx; we.dy = dy; we.shift = shift;
        if (w->wheelEvent(we)) return;
    }
}

void Application::deliverMove(Widget* top, int x, int y) {
    if (pressed_ && popup_ && pressed_ != popup_ && insidePopup(top, x, y)) {   // dragging from a combo / menu title into its popup
        Point b = popup_->posInWindow();
        MouseEvent me; me.x = x - b.x; me.y = y - b.y;
        popup_->mouseMoveEvent(me);
        return;
    }
    if (pressed_) {
        Point base = pressed_->posInWindow();
        MouseEvent me; me.x = x - base.x; me.y = y - base.y; me.button = 0;
        pressed_->mouseMoveEvent(me);
        return;
    }
    if (blockedByModal(top)) return;
    Point lp;
    Widget* w = (x < 0 || y < 0) ? nullptr : top->childAt(x, y, &lp);   // (-1,-1) = pointer left the window
    if (w != hovered_) {
        if (hovered_) hovered_->leaveEvent();
        hovered_ = w;
        if (hovered_) hovered_->enterEvent();
    }
    if (w && w->hasMouseTracking()) { MouseEvent me; me.x = lp.x; me.y = lp.y; w->mouseMoveEvent(me); }
}

void Application::deliverRelease(Widget* top, int x, int y, int button) {
    if (!pressed_) return;
    if (popup_ && pressed_ != popup_ && insidePopup(top, x, y)) {   // released over the popup it opened: the popup gets it
        Point b = popup_->posInWindow();
        MouseEvent me; me.x = x - b.x; me.y = y - b.y; me.button = button;
        Widget* p = popup_; pressed_ = nullptr;
        p->mouseReleaseEvent(me);
        return;
    }
    Point base = pressed_->posInWindow();
    MouseEvent me; me.x = x - base.x; me.y = y - base.y; me.button = button;
    Widget* w = pressed_;
    pressed_ = nullptr;
    w->mouseReleaseEvent(me);
}

void Application::deliverKey(Widget* top, const KeyEvent& ke) {
    if (blockedByModal(top)) return;
    if (popup_ && popup_->topLevel() == top) { KeyEvent copy = ke; popup_->keyPressEvent(copy); return; }
    if (ke.ctrl && mqDispatchShortcut(top, ke)) return;            // a menu action's shortcut
    if (ke.key == Key_Tab) { focusNext(top, !ke.shift); return; }
    if (focus_ && focus_->topLevel() == top) { KeyEvent copy = ke; focus_->keyPressEvent(copy); }
}

void Application::requestClose(Widget* top) {
    if (blockedByModal(top)) return;      // closing the main window while a message box is up
    top->hide();
    top->closed.emit();
    if (modalDepth_ == 0 && visibleTopCount() == 0) quit_ = true;
}

void Application::fireTimers() {
    long long now = nowMs();
    auto list = Timer::g_timers();
    for (Timer* t : list) {
        // a slot may have deleted another timer of this list (e.g. a singleShot): skip dead ones
        auto& live = Timer::g_timers();
        if (std::find(live.begin(), live.end(), t) == live.end()) continue;
        if (!t->active_) continue;
        if (t->deadline_ <= now) {
            if (t->single_) {
                t->active_ = false; t->timeout.emit();
                auto& live2 = Timer::g_timers();             // the slot may have deleted it
                if (t->autoDelete_ && std::find(live2.begin(), live2.end(), t) != live2.end()) delete t;
            }
            else { t->deadline_ = now + t->interval_; t->timeout.emit(); }
        }
    }
}

long long Application::nextTimerMs() {
    long long now = nowMs(), best = -1;
    for (Timer* t : Timer::g_timers()) {
        if (!t->active_) continue;
        long long d = t->deadline_ - now;
        if (d < 0) d = 0;
        if (best < 0 || d < best) best = d;
    }
    return best;
}

/* ============================================================
 * 15. PLATFORM BACKEND — X11 (Linux)
 * ============================================================ */
#ifndef __APPLE__

namespace x11 {
Display* dpy = nullptr;
int screen = 0;
GC gc = nullptr;
XFontSet fs = nullptr;
Atom wmDelete = 0;
int fontAscent = 10, fontDescent = 3;
std::map<XID, Widget*> wins;
std::map<XID, std::pair<Pixmap, Size>> bufs;   // win -> (pixmap, size)
std::vector<Widget*> dirty;                     // windows to repaint before the loop sleeps
int wakePipe[2] = { -1, -1 };                   // Application::post() from other threads writes a byte here
Window clipWin = 0;                             // owns our CLIPBOARD selection
std::string clipText;                           // what we offer while we own it
Atom aClipboard = 0, aUtf8 = 0, aTargets = 0, aProp = 0;
struct Child {                                  // a RenderView / GLWidget window
    Window win = 0, top = 0;                    // win 0 = gone (destroyed with its top window)
    void* owner = nullptr;
#ifdef MINIQT_OPENGL
    GLXContext ctx = nullptr;
    XVisualInfo* vi = nullptr;
    Colormap cmap = 0;
#endif
};
std::vector<Child*> children;
void freeChildGL(Child* c) {
#ifdef MINIQT_OPENGL
    if (c->ctx) { if (glXGetCurrentContext() == c->ctx) glXMakeCurrent(dpy, None, nullptr); glXDestroyContext(dpy, c->ctx); c->ctx = nullptr; }
    if (c->cmap) { XFreeColormap(dpy, c->cmap); c->cmap = 0; }
    if (c->vi) { XFree(c->vi); c->vi = nullptr; }
#else
    (void)c;
#endif
}
int cascade = 0;

inline Window winOf(Widget* w) { return (Window)(uintptr_t)w->nativeHandle(); }
void paintNow(Widget* top);

unsigned long pixel(const Color& c) {
    static std::map<uint32_t, unsigned long> cache;
    auto it = cache.find(c.rgb());
    if (it != cache.end()) return it->second;
    XColor xc;
    xc.red = c.r * 257; xc.green = c.g * 257; xc.blue = c.b * 257;
    xc.flags = DoRed | DoGreen | DoBlue;
    XAllocColor(dpy, DefaultColormap(dpy, screen), &xc);
    cache[c.rgb()] = xc.pixel;
    return xc.pixel;
}

XFontSet loadFontSet() {
    const char* prefs[] = {
        "-*-dejavu sans-medium-r-normal-*-13-*-*-*-*-*-*-*",
        "-*-liberation sans-medium-r-normal-*-13-*-*-*-*-*-*-*",
        "-*-helvetica-medium-r-normal-*-13-*-*-*-*-*-*-*",
        "-*-fixed-medium-r-normal-*-13-*-*-*-*-*-*-*",
        "fixed", nullptr
    };
    char** missing = nullptr; int nmiss = 0;
    for (int i = 0; prefs[i]; ++i) {
        XFontSet f = XCreateFontSet(dpy, prefs[i], &missing, &nmiss, nullptr);
        if (missing) { XFreeStringList(missing); missing = nullptr; }
        if (f) return f;
    }
    return nullptr;
}
} // namespace x11

/* --- Painter (X11) --- */

void Painter::applyClip() {
    if (clips_.empty()) { XSetClipMask(dpy_, gc_, None); return; }
    const Rect& r = clips_.back();
    XRectangle xr; xr.x = (short)r.x; xr.y = (short)r.y;
    xr.width = (unsigned short)std::max(0, r.w); xr.height = (unsigned short)std::max(0, r.h);
    XSetClipRectangles(dpy_, gc_, 0, 0, &xr, 1, YXBanded);
}

void Painter::pushClip(const Rect& r) {
    Rect abs = r.translated(ox_, oy_);
    if (!clips_.empty()) abs = abs.intersected(clips_.back());
    clips_.push_back(abs);
}
void Painter::popClip() { if (!clips_.empty()) clips_.pop_back(); }

void Painter::fillRect(int x, int y, int w, int h) {
    if (w <= 0 || h <= 0) return;
    XSetForeground(dpy_, gc_, x11::pixel(brush_));
    applyClip();
    XFillRectangle(dpy_, drw_, gc_, x + ox_, y + oy_, w, h);
}

void Painter::drawRect(int x, int y, int w, int h) {
    if (!hasPen_ || w <= 0 || h <= 0) return;
    XSetForeground(dpy_, gc_, x11::pixel(pen_));
    applyClip();
    XDrawRectangle(dpy_, drw_, gc_, x + ox_, y + oy_, w - 1, h - 1);
}

void Painter::drawLine(int x1, int y1, int x2, int y2) {
    if (!hasPen_) return;
    XSetForeground(dpy_, gc_, x11::pixel(pen_));
    applyClip();
    XDrawLine(dpy_, drw_, gc_, x1 + ox_, y1 + oy_, x2 + ox_, y2 + oy_);
}

void Painter::fillEllipse(int x, int y, int w, int h) {
    XSetForeground(dpy_, gc_, x11::pixel(brush_));
    applyClip();
    XFillArc(dpy_, drw_, gc_, x + ox_, y + oy_, w, h, 0, 360 * 64);
}

void Painter::fillRoundedRect(const Rect& r, int rad) {
    int x = r.x + ox_, y = r.y + oy_, w = r.w, h = r.h;
    if (rad * 2 > w) rad = w / 2;
    if (rad * 2 > h) rad = h / 2;
    if (rad <= 0) { fillRect(r.x, r.y, w, h); return; }
    int d = rad * 2;
    XSetForeground(dpy_, gc_, x11::pixel(brush_));
    applyClip();
    XFillRectangle(dpy_, drw_, gc_, x + rad, y, w - d, h);
    XFillRectangle(dpy_, drw_, gc_, x, y + rad, rad, h - d);
    XFillRectangle(dpy_, drw_, gc_, x + w - rad, y + rad, rad, h - d);
    XFillArc(dpy_, drw_, gc_, x, y, d, d, 90 * 64, 90 * 64);
    XFillArc(dpy_, drw_, gc_, x + w - d, y, d, d, 0, 90 * 64);
    XFillArc(dpy_, drw_, gc_, x, y + h - d, d, d, 180 * 64, 90 * 64);
    XFillArc(dpy_, drw_, gc_, x + w - d, y + h - d, d, d, 270 * 64, 90 * 64);
}

void Painter::drawText(int x, int y, const String& s) {
    if (!x11::fs || s.isEmpty()) return;
    XSetForeground(dpy_, gc_, x11::pixel(pen_));
    applyClip();
    // Xutf8DrawString(display, drawable, fontset, gc, x, baseline_y, text, bytes)
    MQT_DrawStr(dpy_, drw_, x11::fs, gc_, x + ox_, y + oy_ + x11::fontAscent,
                s.c_str(), s.byteSize());
}

/* --- platform glue --- */

Size platformMeasure(const String& s, int /*px*/) {
    if (!x11::fs) return Size(s.length() * 7, 14);
    XRectangle ink, log;
    MQT_Extents(x11::fs, s.c_str(), s.byteSize(), &ink, &log);   // (fontset, text, bytes, ink, logical)
    return Size(log.width, x11::fontAscent + x11::fontDescent);
}

int platformFontHeight(int /*px*/) {
    return x11::fontAscent + x11::fontDescent;
}

void platformShow(Widget* w) {
    if (!w->isWindow()) return;
    Application* app = Application::instance();
    Window win = x11::winOf(w);
    if (!win) {
        int cx = 120 + (x11::cascade % 6) * 32, cy = 90 + (x11::cascade % 6) * 28;
        x11::cascade++;
        win = XCreateSimpleWindow(x11::dpy, DefaultRootWindow(x11::dpy),
                                  cx, cy, std::max(1, w->width()), std::max(1, w->height()),
                                  0, x11::pixel(Color(0, 0, 0)), x11::pixel(theme()->window));
        XSelectInput(x11::dpy, win,
                     ExposureMask | StructureNotifyMask | KeyPressMask |
                     ButtonPressMask | ButtonReleaseMask | PointerMotionMask |
                     EnterWindowMask | LeaveWindowMask);
        XSetWMProtocols(x11::dpy, win, &x11::wmDelete, 1);
        x11::wins[win] = w;
        w->setNativeHandle((void*)(uintptr_t)win);
        app->registerTop(w);
        // let the window manager respect the widget's minimum / fixed size
        XSizeHints* sh = XAllocSizeHints();
        if (sh) {
            Size mn = w->minimumSize();
            sh->flags = PMinSize; sh->min_width = std::max(1, mn.w); sh->min_height = std::max(1, mn.h);
            XSetWMNormalHints(x11::dpy, win, sh);
            XFree(sh);
        }
    }
    platformSetTitle(w);
    XMapRaised(x11::dpy, win);
}

void platformSetTitle(Widget* w) {
    Window win = x11::winOf(w);
    if (!win) return;
    const String& t = w->windowTitle();
    XStoreName(x11::dpy, win, t.c_str());
    // UTF-8 title for modern window managers (XStoreName is Latin-1 only)
    Atom netName = XInternAtom(x11::dpy, "_NET_WM_NAME", False);
    Atom utf8 = XInternAtom(x11::dpy, "UTF8_STRING", False);
    XChangeProperty(x11::dpy, win, netName, utf8, 8, PropModeReplace,
                    (const unsigned char*)t.c_str(), t.byteSize());
}

void platformResizeWindow(Widget* w) {
    Window win = x11::winOf(w);
    if (win) XResizeWindow(x11::dpy, win, std::max(1, w->width()), std::max(1, w->height()));
}

void platformHide(Widget* w) {
    Window win = x11::winOf(w);
    if (win) XUnmapWindow(x11::dpy, win);
}

void platformClose(Widget* w) {
    Window win = x11::winOf(w);
    if (!win) return;
    for (x11::Child* c : x11::children)            // X destroys the child windows with it: mark them gone
        if (c->top == win && c->win) { x11::freeChildGL(c); c->win = 0; }
    x11::dirty.erase(std::remove(x11::dirty.begin(), x11::dirty.end(), w), x11::dirty.end());
    auto b = x11::bufs.find(win);
    if (b != x11::bufs.end()) {
        if (b->second.first) XFreePixmap(x11::dpy, b->second.first);
        x11::bufs.erase(b);
    }
    x11::wins.erase(win);
    XDestroyWindow(x11::dpy, win);
    w->setNativeHandle(nullptr);
}

// update() can be called many times per event: just mark the window, paint once before sleeping
void platformRepaint(Widget* top) {
    if (!top || !top->nativeHandle()) return;
    if (std::find(x11::dirty.begin(), x11::dirty.end(), top) == x11::dirty.end()) x11::dirty.push_back(top);
}

void x11::paintNow(Widget* top) {
    if (!top || !top->isVisible() || !top->nativeHandle()) return;
    mqSyncNativeChildren(top);                 // RenderView / GLWidget windows follow the layout
    Window win = x11::winOf(top);
    int W = top->width(), H = top->height();
    if (W < 1 || H < 1) return;
    auto& slot = x11::bufs[win];
    if (!slot.first || slot.second.w != W || slot.second.h != H) {
        if (slot.first) XFreePixmap(x11::dpy, slot.first);
        slot.first = XCreatePixmap(x11::dpy, win, W, H, DefaultDepth(x11::dpy, x11::screen));
        slot.second = Size(W, H);
    }
    Painter p;
    p.setTarget(x11::dpy, slot.first, x11::gc);
    top->paintTree(p);
    // the GC still carries the last widget's clip: without this reset only that widget's
    // rectangle was copied to the screen (= everything but the last-painted widget vanished)
    XSetClipMask(x11::dpy, x11::gc, None);
    XCopyArea(x11::dpy, slot.first, win, x11::gc, 0, 0, W, H, 0, 0);
}

void Application::handleXEvent(const XEvent& e) {
    if (e.type == SelectionRequest) {               // another program pastes what we copied
        const XSelectionRequestEvent& r = e.xselectionrequest;
        XSelectionEvent ev{}; ev.type = SelectionNotify; ev.display = r.display; ev.requestor = r.requestor;
        ev.selection = r.selection; ev.target = r.target; ev.time = r.time; ev.property = None;
        Atom prop = r.property != None ? r.property : r.target;
        if (r.target == x11::aTargets) {
            Atom t[3] = { x11::aTargets, x11::aUtf8, XA_STRING };
            XChangeProperty(x11::dpy, r.requestor, prop, XA_ATOM, 32, PropModeReplace, (unsigned char*)t, 3); ev.property = prop;
        } else if (r.target == x11::aUtf8 || r.target == XA_STRING) {
            XChangeProperty(x11::dpy, r.requestor, prop, r.target, 8, PropModeReplace, (const unsigned char*)x11::clipText.data(), (int)x11::clipText.size()); ev.property = prop;
        }
        XSendEvent(x11::dpy, r.requestor, False, 0, (XEvent*)&ev); XFlush(x11::dpy);
        return;
    }
    if (e.type == SelectionClear) { if (e.xselectionclear.window == x11::clipWin) x11::clipText.clear(); return; }
    if (e.type == Expose)
        for (x11::Child* c : x11::children)
            if (c->win && c->win == e.xexpose.window) { if (e.xexpose.count == 0) mqChildExposed(c->owner); return; }
    auto it = x11::wins.find(e.xany.window);
    Widget* w = (it != x11::wins.end()) ? it->second : nullptr;
    switch (e.type) {
    case Expose:
        if (e.xexpose.count == 0 && w) platformRepaint(w);
        break;
    case MapNotify:
        if (w) platformRepaint(w);
        break;
    case ConfigureNotify: {
        if (!w) break;
        int nw = e.xconfigure.width, nh = e.xconfigure.height;
        if (nw != w->width() || nh != w->height()) w->resize(nw, nh);
        break;
    }
    case ButtonPress:
        if (!w) break;
        if (e.xbutton.button >= 4 && e.xbutton.button <= 7) {   // the wheel (before: delivered as clicks)
            int b = e.xbutton.button;
            deliverWheel(w, e.xbutton.x, e.xbutton.y, b == 6 ? 1 : b == 7 ? -1 : 0, b == 4 ? 1 : b == 5 ? -1 : 0, (e.xbutton.state & ShiftMask) != 0);
            break;
        }
        XSetInputFocus(x11::dpy, e.xbutton.window, RevertToParent, CurrentTime);
        deliverPress(w, e.xbutton.x, e.xbutton.y, e.xbutton.button);
        break;
    case ButtonRelease:
        if (w && (e.xbutton.button < 4 || e.xbutton.button > 7)) deliverRelease(w, e.xbutton.x, e.xbutton.y, e.xbutton.button);
        break;
    case MotionNotify:
        if (w) deliverMove(w, e.xmotion.x, e.xmotion.y);
        break;
    case KeyPress: {
        if (!w) break;
        char buf[8]; KeySym ks;
        int n = XLookupString((XKeyEvent*)&e, buf, sizeof buf - 1, &ks, nullptr);
        KeyEvent ke;
        switch (ks) {
        case XK_Left:  ke.key = Key_Left; break;
        case XK_Right: ke.key = Key_Right; break;
        case XK_Up:    ke.key = Key_Up; break;
        case XK_Down:  ke.key = Key_Down; break;
        case XK_Home:  ke.key = Key_Home; break;
        case XK_End:   ke.key = Key_End; break;
        case XK_BackSpace: ke.key = Key_Backspace; break;
        case XK_Delete: ke.key = Key_Delete; break;
        case XK_Return: case XK_KP_Enter: ke.key = Key_Enter; ke.ch = '\r'; break;
        case XK_Tab:   ke.key = Key_Tab; break;
        case XK_ISO_Left_Tab: ke.key = Key_Tab; break;      // what Shift+Tab sends on most keymaps
        case XK_Escape: ke.key = Key_Escape; break;
        case XK_Prior: case XK_KP_Prior: ke.key = Key_PageUp; break;
        case XK_Next: case XK_KP_Next: ke.key = Key_PageDown; break;
        default: {
            // keysym -> Unicode: Latin-1 keysyms are the code point, 0x01xxxxxx keysyms carry it;
            // otherwise decode the bytes (may be UTF-8: taking only buf[0] broke 'ö', 'é', ...)
            uint32_t cp = 0;
            if ((ks >= 0x20 && ks <= 0x7e) || (ks >= 0xa0 && ks <= 0xff)) cp = (uint32_t)ks;
            else if ((ks & 0xff000000) == 0x01000000) cp = (uint32_t)(ks & 0x00ffffff);
            else if (n > 0) cp = String(std::string(buf, n)).charAt(0);
            if (cp >= 32 && cp != 127) ke.ch = cp;
            break;
        }
        }
        ke.shift = (e.xkey.state & ShiftMask) != 0;
        ke.ctrl = (e.xkey.state & ControlMask) != 0;
        deliverKey(w, ke);
        break;
    }
    case ClientMessage:
        if (w && (Atom)e.xclient.data.l[0] == x11::wmDelete) requestClose(w);
        break;
    case LeaveNotify:
        // clears hover; not while a button is held (a slider drag would jump to the start)
        // NotifyInferior = the pointer only went onto a RenderView window inside: still in the window
        if (e.xcrossing.detail == NotifyInferior) break;
        if (w && !(e.xcrossing.state & (Button1Mask | Button2Mask | Button3Mask))) deliverMove(w, -1, -1);
        break;
    default: break;
    }
}

void Application::execStep() {
    while (XPending(x11::dpy)) {
        XEvent e;
        XNextEvent(x11::dpy, &e);
        handleXEvent(e);
    }
    if (x11::wakePipe[0] >= 0) { char buf[64]; while (read(x11::wakePipe[0], buf, sizeof buf) > 0) {} }
    runPosted();
    fireTimers();
    if (!x11::dirty.empty()) {                 // paint everything that changed, once
        auto list = x11::dirty; x11::dirty.clear();
        for (Widget* t : list) x11::paintNow(t);
        XFlush(x11::dpy);
    }
    if (!quit_ && !XPending(x11::dpy)) {
        long long t = mqHavePosted() ? 0 : nextTimerMs();
        fd_set fds; FD_ZERO(&fds); FD_SET(xfd_, &fds);
        int maxfd = xfd_;
        if (x11::wakePipe[0] >= 0) { FD_SET(x11::wakePipe[0], &fds); maxfd = std::max(maxfd, x11::wakePipe[0]); }
        if (t < 0) {
            select(maxfd + 1, &fds, nullptr, nullptr, nullptr);
        } else {
            timeval tv;
            tv.tv_sec = t / 1000;
            tv.tv_usec = (t % 1000) * 1000;
            select(maxfd + 1, &fds, nullptr, nullptr, &tv);
        }
    }
}

Application::Application(int& argc, char** argv) {
    (void)argc; (void)argv;
    g_app_ = this;
    setlocale(LC_ALL, "");
    x11::dpy = XOpenDisplay(nullptr);
    if (!x11::dpy) { fprintf(stderr, "miniqt: cannot open X display\n"); exit(1); }
    x11::screen = DefaultScreen(x11::dpy);
    xfd_ = ConnectionNumber(x11::dpy);
    x11::fs = x11::loadFontSet();
    if (x11::fs) {
        // XFontSetExtents only has max_ink_extent / max_logical_extent (rectangles, y = -ascent)
        XFontSetExtents* fe = XExtentsOfFontSet(x11::fs);
        if (fe) {
            int asc = -fe->max_logical_extent.y, desc = fe->max_logical_extent.height - asc;
            x11::fontAscent = asc > 0 ? asc : 10;
            x11::fontDescent = desc > 0 ? desc : 3;
        }
    }
    XGCValues gv; gv.graphics_exposures = False;
    x11::gc = XCreateGC(x11::dpy, DefaultRootWindow(x11::dpy), GCGraphicsExposures, &gv);
    x11::wmDelete = XInternAtom(x11::dpy, "WM_DELETE_WINDOW", False);
    xdpy_ = x11::dpy; xgc_ = x11::gc; xfs_ = x11::fs; wmDelete_ = x11::wmDelete;
    if (pipe(x11::wakePipe) == 0) {
        for (int fd : x11::wakePipe) { fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK); fcntl(fd, F_SETFD, FD_CLOEXEC); }
    } else x11::wakePipe[0] = x11::wakePipe[1] = -1;
    x11::aClipboard = XInternAtom(x11::dpy, "CLIPBOARD", False);
    x11::aUtf8 = XInternAtom(x11::dpy, "UTF8_STRING", False);
    x11::aTargets = XInternAtom(x11::dpy, "TARGETS", False);
    x11::aProp = XInternAtom(x11::dpy, "MQT_CLIPBOARD", False);
    x11::clipWin = XCreateSimpleWindow(x11::dpy, DefaultRootWindow(x11::dpy), 0, 0, 1, 1, 0, 0, 0);
}

void* platformChildCreate(Widget* top, int kind, void* owner) {
    Window tw = x11::winOf(top);
    if (!tw || !x11::dpy) return nullptr;
    x11::Child* c = new x11::Child();
    c->top = tw; c->owner = owner;
    XSetWindowAttributes a; std::memset(&a, 0, sizeof a);
    a.event_mask = ExposureMask;                 // mouse / keys are NOT selected: they go to the miniqt window, or to SDL
    if (kind == 1) {
#ifdef MINIQT_OPENGL
        int at1[] = { GLX_RGBA, GLX_DOUBLEBUFFER, GLX_RED_SIZE, 8, GLX_GREEN_SIZE, 8, GLX_BLUE_SIZE, 8, GLX_DEPTH_SIZE, 24, None };
        int at2[] = { GLX_RGBA, GLX_DOUBLEBUFFER, GLX_DEPTH_SIZE, 16, None };
        int at3[] = { GLX_RGBA, GLX_DOUBLEBUFFER, None };
        c->vi = glXChooseVisual(x11::dpy, x11::screen, at1);
        if (!c->vi) c->vi = glXChooseVisual(x11::dpy, x11::screen, at2);
        if (!c->vi) c->vi = glXChooseVisual(x11::dpy, x11::screen, at3);
        if (!c->vi) { fprintf(stderr, "miniqt: no OpenGL (GLX) visual on this display\n"); delete c; return nullptr; }
        c->cmap = XCreateColormap(x11::dpy, tw, c->vi->visual, AllocNone);
        a.colormap = c->cmap; a.border_pixel = 0;
        c->win = XCreateWindow(x11::dpy, tw, 0, 0, 1, 1, 0, c->vi->depth, InputOutput, c->vi->visual,
                               CWColormap | CWBorderPixel | CWEventMask, &a);
        c->ctx = glXCreateContext(x11::dpy, c->vi, nullptr, True);
        if (!c->ctx) c->ctx = glXCreateContext(x11::dpy, c->vi, nullptr, False);
        if (!c->ctx) {
            fprintf(stderr, "miniqt: could not create an OpenGL context\n");
            XDestroyWindow(x11::dpy, c->win); x11::freeChildGL(c); delete c; return nullptr;
        }
#else
        delete c; return nullptr;                // GLWidget needs -DMINIQT_OPENGL
#endif
    } else {
        a.background_pixel = BlackPixel(x11::dpy, x11::screen);
        c->win = XCreateWindow(x11::dpy, tw, 0, 0, 1, 1, 0, CopyFromParent, InputOutput, CopyFromParent,
                               CWBackPixel | CWEventMask, &a);
    }
    x11::children.push_back(c);
    XSync(x11::dpy, False);    // the server has it NOW: SDL etc. use their own X connection and query it right away
    return c;
}
void platformChildPlace(void* child, const Rect& r, bool visible) {
    x11::Child* c = (x11::Child*)child;
    if (!c || !c->win) return;
    XMoveResizeWindow(x11::dpy, c->win, r.x, r.y, std::max(1, r.w), std::max(1, r.h));
    if (visible) XMapWindow(x11::dpy, c->win); else XUnmapWindow(x11::dpy, c->win);
    XSync(x11::dpy, False);    // placed before anyone (SDL) asks for its size
}
void platformChildDestroy(void* child) {
    x11::Child* c = (x11::Child*)child;
    if (!c) return;
    x11::children.erase(std::remove(x11::children.begin(), x11::children.end(), c), x11::children.end());
    if (c->win && x11::dpy) { x11::freeChildGL(c); XDestroyWindow(x11::dpy, c->win); XFlush(x11::dpy); }
    else x11::freeChildGL(c);
    delete c;
}
bool platformChildDead(void* child) { return !child || ((x11::Child*)child)->win == 0; }
uintptr_t platformChildHandle(void* child) { return child ? (uintptr_t)((x11::Child*)child)->win : 0; }
Size platformChildPixelSize(void*, const Size& s) { return s; }
bool platformGLMakeCurrent(void* child) {
#ifdef MINIQT_OPENGL
    x11::Child* c = (x11::Child*)child;
    return c && c->win && c->ctx && glXMakeCurrent(x11::dpy, c->win, c->ctx) == True;
#else
    (void)child; return false;
#endif
}
void platformGLDoneCurrent(void*) {
#ifdef MINIQT_OPENGL
    glXMakeCurrent(x11::dpy, None, nullptr);
#endif
}
void platformGLSwap(void* child) {
#ifdef MINIQT_OPENGL
    x11::Child* c = (x11::Child*)child;
    if (c && c->win) glXSwapBuffers(x11::dpy, c->win);
#else
    (void)child;
#endif
}
#ifdef MINIQT_OPENGL
struct MqGLSaved { Display* dpy; GLXDrawable draw; GLXDrawable read; GLXContext ctx; };
#endif
void* platformGLSaveCurrent() {
#ifdef MINIQT_OPENGL
    GLXContext ctx = glXGetCurrentContext();
    if (!ctx) return nullptr;
    return new MqGLSaved{ glXGetCurrentDisplay(), glXGetCurrentDrawable(), glXGetCurrentReadDrawable(), ctx };
#else
    return nullptr;
#endif
}
void platformGLRestoreCurrent(void* saved) {
#ifdef MINIQT_OPENGL
    MqGLSaved* sv = (MqGLSaved*)saved;
    if (!sv) return;
    if (glXGetCurrentContext() != sv->ctx && sv->dpy) glXMakeContextCurrent(sv->dpy, sv->draw, sv->read, sv->ctx);
    delete sv;
#else
    (void)saved;
#endif
}

void platformWake() {
    if (x11::wakePipe[1] >= 0) { char c = 1; ssize_t r = write(x11::wakePipe[1], &c, 1); (void)r; }
}
void platformSetClipboard(const String& s) {
    if (!x11::dpy) return;
    x11::clipText = s.toStdString();
    XSetSelectionOwner(x11::dpy, x11::aClipboard, x11::clipWin, CurrentTime);
    XFlush(x11::dpy);
}
String platformGetClipboard() {
    if (!x11::dpy) return String();
    Window owner = XGetSelectionOwner(x11::dpy, x11::aClipboard);
    if (owner == None) return String();
    if (owner == x11::clipWin) return String(x11::clipText);
    XConvertSelection(x11::dpy, x11::aClipboard, x11::aUtf8, x11::aProp, x11::clipWin, CurrentTime);
    XFlush(x11::dpy);
    long long until = nowMs() + 1000;                 // the other program answers with SelectionNotify
    XEvent e;
    for (;;) {
        if (XCheckTypedWindowEvent(x11::dpy, x11::clipWin, SelectionNotify, &e)) break;
        if (nowMs() > until) return String();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    if (e.xselection.property == None) return String();
    Atom type; int fmt; unsigned long n = 0, rest = 0; unsigned char* data = nullptr;
    String out;
    if (XGetWindowProperty(x11::dpy, x11::clipWin, x11::aProp, 0, 1 << 24, True, AnyPropertyType, &type, &fmt, &n, &rest, &data) == Success && data) {
        if (fmt == 8) out = String(std::string((const char*)data, n));
        XFree(data);
    }
    return out;
}

Application::~Application() {
    Timer::deletePendingSingleShots();   // singleShots that never fired: freed, no leak at exit
    if (g_app_ == this) g_app_ = nullptr;
    for (int& fd : x11::wakePipe) if (fd >= 0) { close(fd); fd = -1; }
}

} // namespace mqt   (end of the X11 backend)

#else  /* ============================================================
        * 16. PLATFORM BACKEND — Cocoa (macOS, Objective-C++)
        *     Objective-C classes must be declared at global scope, so the
        *     mqt namespace is closed here and reopened for the C++ part.
        * ============================================================ */

} // namespace mqt

#if __has_feature(objc_arc)
#  define MQ_RELEASE(x) ((void)0)
#else
#  define MQ_RELEASE(x) [(x) release]
#endif


@interface MQView : NSView {
@public
    mqt::Widget* w_;
}
- (instancetype)initWithWidget:(mqt::Widget*)w;
@end

@interface MQWinDelegate : NSObject <NSWindowDelegate> {
    mqt::Widget* _widget;
}
@property (assign) mqt::Widget* widget;
@end

@interface MQQuitTarget : NSObject
- (void)mqQuit:(id)sender;
@end

@implementation MQQuitTarget
- (void)mqQuit:(id)sender { (void)sender; mqt::Application::quit(); }
@end

@implementation MQWinDelegate
@synthesize widget = _widget;     // explicit: works with or without property auto-synthesis
- (BOOL)windowShouldClose:(NSWindow*)sender {
    (void)sender;
    if (mqt::Application::instance() && self.widget)
        mqt::Application::instance()->requestClose(self.widget);
    return NO;                     // we hide it ourselves; the C++ Widget owns the window
}
@end

@interface MQChildView : NSView {                  // a RenderView / GLWidget area
@public
    void* owner_;
}
@end
@implementation MQChildView
- (BOOL)isFlipped { return YES; }
- (BOOL)isOpaque { return YES; }
- (void)drawRect:(NSRect)r {
    [[NSColor blackColor] setFill];
    NSRectFill(r);
    if (owner_) mqt::mqChildExposed(owner_);
}
// mouse events are not handled here: they go up to the MQView (the miniqt window), unless SDL takes over the view
@end

@implementation MQView

- (instancetype)initWithWidget:(mqt::Widget*)w {
    NSRect r = NSMakeRect(0, 0, w->width(), w->height());
    if ((self = [super initWithFrame:r])) { w_ = w; }
    return self;
}
- (BOOL)isFlipped { return YES; }                 // y grows downwards, like X11 / Qt
- (BOOL)acceptsFirstResponder { return YES; }
- (BOOL)acceptsFirstMouse:(NSEvent*)e { (void)e; return YES; }

- (void)updateTrackingAreas {                     // mouse moved / exited events (hover)
    for (NSTrackingArea* a in [self trackingAreas]) [self removeTrackingArea:a];
    NSTrackingArea* ta = [[NSTrackingArea alloc]
        initWithRect:NSZeroRect
             options:(NSTrackingMouseEnteredAndExited | NSTrackingMouseMoved |
                      NSTrackingActiveInKeyWindow | NSTrackingInVisibleRect)
               owner:self userInfo:nil];
    [self addTrackingArea:ta];
    MQ_RELEASE(ta);
    [super updateTrackingAreas];
}

- (void)setFrameSize:(NSSize)s {                  // window resized by the user
    [super setFrameSize:s];
    if (w_) w_->resize((int)s.width, (int)s.height);
}

- (void)drawRect:(NSRect)dirty {
    (void)dirty;
    if (!w_) return;
    CGContextRef ctx = [[NSGraphicsContext currentContext] CGContext];
    if (!ctx) return;
    mqt::Painter p;
    p.setContext(ctx);
    w_->paintTree(p);
}

- (NSPoint)mqPoint:(NSEvent*)e { return [self convertPoint:[e locationInWindow] fromView:nil]; }
- (void)mqPress:(NSEvent*)e button:(int)b {
    NSPoint p = [self mqPoint:e];
    if (mqt::Application::instance()) mqt::Application::instance()->deliverPress(w_, (int)p.x, (int)p.y, b);
}
- (void)mqRelease:(NSEvent*)e button:(int)b {
    NSPoint p = [self mqPoint:e];
    if (mqt::Application::instance()) mqt::Application::instance()->deliverRelease(w_, (int)p.x, (int)p.y, b);
}
- (void)mqMove:(NSEvent*)e {
    NSPoint p = [self mqPoint:e];
    if (mqt::Application::instance()) mqt::Application::instance()->deliverMove(w_, (int)p.x, (int)p.y);
}
- (void)mouseDown:(NSEvent*)e       { [self mqPress:e button:1]; }
- (void)rightMouseDown:(NSEvent*)e  { [self mqPress:e button:3]; }
- (void)otherMouseDown:(NSEvent*)e  { [self mqPress:e button:2]; }
- (void)mouseUp:(NSEvent*)e         { [self mqRelease:e button:1]; }
- (void)rightMouseUp:(NSEvent*)e    { [self mqRelease:e button:3]; }
- (void)otherMouseUp:(NSEvent*)e    { [self mqRelease:e button:2]; }
- (void)mouseDragged:(NSEvent*)e    { [self mqMove:e]; }
- (void)rightMouseDragged:(NSEvent*)e { [self mqMove:e]; }
- (void)mouseMoved:(NSEvent*)e      { [self mqMove:e]; }
- (void)scrollWheel:(NSEvent*)e {                 // trackpads give fine steps: add them up into notches
    static double accY = 0, accX = 0;
    double dy = [e scrollingDeltaY], dx = [e scrollingDeltaX];
    if ([e hasPreciseScrollingDeltas]) { dy /= 12.0; dx /= 12.0; }
    accY += dy; accX += dx;
    int ny = (int)accY, nx = (int)accX;
    if (ny == 0 && nx == 0) return;
    accY -= ny; accX -= nx;
    NSPoint p = [self mqPoint:e];
    if (mqt::Application::instance())
        mqt::Application::instance()->deliverWheel(w_, (int)p.x, (int)p.y, nx, ny, ([e modifierFlags] & NSEventModifierFlagShift) != 0);
}
- (void)mouseExited:(NSEvent*)e {
    (void)e;
    if ([NSEvent pressedMouseButtons] == 0 && mqt::Application::instance())
        mqt::Application::instance()->deliverMove(w_, -1, -1);   // clears hover
}

- (void)keyDown:(NSEvent*)e {
    mqt::KeyEvent ke;
    bool namedKey = true;                // false: a character key (letters, digits...)
    switch ([e keyCode]) {
    case 123: ke.key = mqt::Key_Left; break;
    case 124: ke.key = mqt::Key_Right; break;
    case 125: ke.key = mqt::Key_Down; break;
    case 126: ke.key = mqt::Key_Up; break;
    case 115: ke.key = mqt::Key_Home; break;
    case 119: ke.key = mqt::Key_End; break;
    case 51:  ke.key = mqt::Key_Backspace; break;
    case 117: ke.key = mqt::Key_Delete; break;
    case 36: case 76: ke.key = mqt::Key_Enter; ke.ch = '\r'; break;
    case 48:  ke.key = mqt::Key_Tab; break;
    case 53:  ke.key = mqt::Key_Escape; break;
    case 116: ke.key = mqt::Key_PageUp; break;
    case 121: ke.key = mqt::Key_PageDown; break;
    default: {
        namedKey = false;
        NSString* s = [e characters];
        if (s && [s length] > 0) {
            uint32_t c = [s characterAtIndex:0];
            if (c >= 0xD800 && c <= 0xDBFF && [s length] > 1) {          // UTF-16 surrogate pair (emoji...)
                uint32_t lo = [s characterAtIndex:1];
                if (lo >= 0xDC00 && lo <= 0xDFFF) c = 0x10000 + ((c - 0xD800) << 10) + (lo - 0xDC00);
            }
            if (c == 127) ke.key = mqt::Key_Backspace;
            else if (c == '\t') ke.key = mqt::Key_Tab;
            else if (c == '\r' || c == 3) { ke.key = mqt::Key_Enter; ke.ch = '\r'; }
            else if (c >= 32 && (c < 0xF700 || c > 0xF8FF)) ke.ch = c;  // F700-F8FF = function keys
        }
        break;
    }
    }
    NSEventModifierFlags mods = [e modifierFlags];
    ke.shift = (mods & NSEventModifierFlagShift) != 0;
    if (mods & (NSEventModifierFlagCommand | NSEventModifierFlagControl)) {   // Cmd+C/V/X/A, Cmd+S... (= Ctrl on Linux)
        NSString* raw = [e charactersIgnoringModifiers];
        uint32_t c = (raw && [raw length] > 0) ? [raw characterAtIndex:0] : 0;
        if ((mods & NSEventModifierFlagCommand) && (c == 'q' || c == 'Q')) return;   // Cmd+Q: the app menu quits
        ke.ctrl = true;
        if (c >= 'A' && c <= 'Z') c += 32;
        if (c >= 32 && c < 127) {
            ke.ch = c;
            // a letter key: Ctrl+C gives character 3 (read as keypad Enter above), Ctrl+I a Tab - it is the letter
            if (!namedKey) ke.key = mqt::Key_Unknown;
        }
    }
    if (mqt::Application::instance()) mqt::Application::instance()->deliverKey(w_, ke);
}
@end

namespace mqt {

struct MacTop { NSWindow* win; MQView* view; MQWinDelegate* delegate; };
struct MacChild {                                // a RenderView / GLWidget
    MQChildView* view = nil;
    MacTop* top = nullptr;
    bool dead = false;                           // its window was closed
#ifdef MINIQT_OPENGL
    NSOpenGLContext* ctx = nil;
#endif
};
static std::vector<MacChild*> g_children;
static int g_cascade = 0;
static std::vector<Widget*> g_dirty;            // windows to display before the loop sleeps
static MQQuitTarget* g_quitTarget = nil;

/* --- Painter (Cocoa / CoreGraphics) --- */

void Painter::pushClip(const Rect& r) {
    Rect abs = r.translated(ox_, oy_);
    if (!clips_.empty()) abs = abs.intersected(clips_.back());
    clips_.push_back(abs);
    CGContextSaveGState(ctx_);
    CGContextClipToRect(ctx_, CGRectMake(abs.x, abs.y, abs.w, abs.h));
}
void Painter::popClip() {
    if (clips_.empty()) return;
    clips_.pop_back();
    CGContextRestoreGState(ctx_);
}

static CGColorSpaceRef rgbSpace() {               // created once (it was leaked on every colour change)
    static CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
    return cs;
}
static void cgSetColor(CGContextRef ctx, const Color& c, bool fill) {
    CGFloat comp[4] = { c.r / 255.0, c.g / 255.0, c.b / 255.0, c.a / 255.0 };
    CGColorRef col = CGColorCreate(rgbSpace(), comp);
    if (fill) CGContextSetFillColorWithColor(ctx, col);
    else CGContextSetStrokeColorWithColor(ctx, col);
    CGColorRelease(col);
}

void Painter::fillRect(int x, int y, int w, int h) {
    if (w <= 0 || h <= 0) return;
    cgSetColor(ctx_, brush_, true);
    CGContextFillRect(ctx_, CGRectMake(x + ox_, y + oy_, w, h));
}

void Painter::drawRect(int x, int y, int w, int h) {
    if (!hasPen_ || w <= 0 || h <= 0) return;
    cgSetColor(ctx_, pen_, false);
    CGContextSetLineWidth(ctx_, 1);
    CGContextStrokeRect(ctx_, CGRectMake(x + ox_ + 0.5, y + oy_ + 0.5, w - 1, h - 1));
}

void Painter::drawLine(int x1, int y1, int x2, int y2) {
    if (!hasPen_) return;
    cgSetColor(ctx_, pen_, false);
    CGContextSetLineWidth(ctx_, 1);
    CGContextMoveToPoint(ctx_, x1 + ox_ + 0.5, y1 + oy_ + 0.5);
    CGContextAddLineToPoint(ctx_, x2 + ox_ + 0.5, y2 + oy_ + 0.5);
    CGContextStrokePath(ctx_);
}

void Painter::fillEllipse(int x, int y, int w, int h) {
    cgSetColor(ctx_, brush_, true);
    CGContextFillEllipseInRect(ctx_, CGRectMake(x + ox_, y + oy_, w, h));
}

void Painter::fillRoundedRect(const Rect& r, int radius) {
    if (r.w <= 0 || r.h <= 0) return;
    CGRect cr = CGRectMake(r.x + ox_, r.y + oy_, r.w, r.h);
    CGFloat rad = radius;
    if (rad * 2 > r.w) rad = r.w / 2.0;
    if (rad * 2 > r.h) rad = r.h / 2.0;
    CGMutablePathRef path = CGPathCreateMutable();
    CGPathAddRoundedRect(path, nullptr, cr, rad, rad);
    cgSetColor(ctx_, brush_, true);
    CGContextAddPath(ctx_, path);
    CGContextFillPath(ctx_);
    CGPathRelease(path);
}

void Painter::drawText(int x, int y, const String& s) {
    if (s.isEmpty()) return;
    NSString* str = [NSString stringWithUTF8String:s.c_str()];
    if (!str) return;                                       // invalid UTF-8
    NSFont* f = [NSFont systemFontOfSize:fontSize_];
    NSColor* col = [NSColor colorWithSRGBRed:pen_.r / 255.0 green:pen_.g / 255.0
                                        blue:pen_.b / 255.0 alpha:pen_.a / 255.0];
    NSDictionary* attrs = @{ NSFontAttributeName: f, NSForegroundColorAttributeName: col };
    // in a flipped view drawAtPoint: takes the TOP-left corner (adding the ascender drew text too low)
    [str drawAtPoint:NSMakePoint(x + ox_, y + oy_) withAttributes:attrs];
}

Size platformMeasure(const String& s, int fontPx) {
    if (s.isEmpty()) return Size(0, platformFontHeight(fontPx));
    NSString* str = [NSString stringWithUTF8String:s.c_str()];
    if (!str) return Size(0, platformFontHeight(fontPx));
    NSSize sz = [str sizeWithAttributes:@{ NSFontAttributeName: [NSFont systemFontOfSize:fontPx] }];
    return Size((int)ceil(sz.width), (int)ceil(sz.height));
}

int platformFontHeight(int fontPx) {
    NSFont* f = [NSFont systemFontOfSize:fontPx];
    return (int)ceil([f ascender] - [f descender] + [f leading]);
}

void platformShow(Widget* w) {
    if (!w->isWindow()) return;
    MacTop* t = (MacTop*)w->nativeHandle();
    if (!t) {
        t = new MacTop();
        CGFloat cx = 140 + (g_cascade % 6) * 32, cy = 480 - (g_cascade % 6) * 28;
        g_cascade++;
        NSRect r = NSMakeRect(cx, cy, w->width(), w->height());
        NSWindow* win = [[NSWindow alloc]
            initWithContentRect:r
                      styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                 NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable)
                        backing:NSBackingStoreBuffered defer:NO];
        [win setReleasedWhenClosed:NO];             // the C++ side decides when it goes away
        MQView* v = [[MQView alloc] initWithWidget:w];
        [win setContentView:v];
        MQWinDelegate* d = [[MQWinDelegate alloc] init];
        d.widget = w;
        [win setDelegate:d];
        [win setAcceptsMouseMovedEvents:YES];
        Size mn = w->minimumSize();
        if (mn.w > 0 || mn.h > 0) [win setContentMinSize:NSMakeSize(mn.w, mn.h)];
        [win makeFirstResponder:v];
        t->win = win; t->view = v; t->delegate = d;
        w->setNativeHandle(t);
        Application::instance()->registerTop(w);
    }
    platformSetTitle(w);
    [t->win makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
}

void platformSetTitle(Widget* w) {
    MacTop* t = (MacTop*)w->nativeHandle();
    if (!t) return;
    NSString* title = [NSString stringWithUTF8String:w->windowTitle().c_str()];
    [t->win setTitle:(title ? title : @"")];
}

void platformResizeWindow(Widget* w) {
    MacTop* t = (MacTop*)w->nativeHandle();
    if (!t) return;
    NSSize cur = [[t->win contentView] frame].size;
    if ((int)cur.width != w->width() || (int)cur.height != w->height())
        [t->win setContentSize:NSMakeSize(w->width(), w->height())];
}

void platformHide(Widget* w) {
    MacTop* t = (MacTop*)w->nativeHandle();
    if (t) [t->win orderOut:nil];
}

void platformClose(Widget* w) {
    MacTop* t = (MacTop*)w->nativeHandle();
    if (!t) return;
    for (MacChild* c : g_children) {               // its RenderView areas go with it
        if (c->top != t || c->dead) continue;
#ifdef MINIQT_OPENGL
        if (c->ctx) { if ([NSOpenGLContext currentContext] == c->ctx) [NSOpenGLContext clearCurrentContext]; [c->ctx clearDrawable]; }
#endif
        [c->view removeFromSuperview];
        c->dead = true;
    }
    g_dirty.erase(std::remove(g_dirty.begin(), g_dirty.end(), w), g_dirty.end());
    t->view->w_ = nullptr;                          // no more events into a deleted widget
    t->delegate.widget = nullptr;
    [t->win setDelegate:nil];
    [t->win orderOut:nil];
    [t->win close];
    MQ_RELEASE(t->view); MQ_RELEASE(t->delegate); MQ_RELEASE(t->win);
    delete t;
    w->setNativeHandle(nullptr);
}

void platformRepaint(Widget* top) {
    if (!top || !top->nativeHandle()) return;
    MacTop* t = (MacTop*)top->nativeHandle();
    [t->view setNeedsDisplay:YES];
    if (std::find(g_dirty.begin(), g_dirty.end(), top) == g_dirty.end()) g_dirty.push_back(top);
}

void Application::execStep() {
    @autoreleasepool {
        runPosted();
        fireTimers();
        if (quit_) return;
        long long t = mqHavePosted() ? 0 : nextTimerMs();
        NSDate* until = (t < 0) ? [NSDate distantFuture] : [NSDate dateWithTimeIntervalSinceNow:t / 1000.0];
        if (!g_dirty.empty()) until = [NSDate date];          // something to paint: don't sleep first
        NSEvent* e = [NSApp nextEventMatchingMask:NSEventMaskAny untilDate:until
                                           inMode:NSDefaultRunLoopMode dequeue:YES];
        while (e) {                                           // handle everything that is queued
            [NSApp sendEvent:e];
            if (quit_) break;
            e = [NSApp nextEventMatchingMask:NSEventMaskAny untilDate:[NSDate distantPast]
                                      inMode:NSDefaultRunLoopMode dequeue:YES];
        }
        [NSApp updateWindows];
        std::vector<Widget*> list; list.swap(g_dirty);         // paint what changed, once
        for (Widget* w : list) {
            MacTop* mt = (MacTop*)w->nativeHandle();
            if (mt && w->isVisible()) { mqSyncNativeChildren(w); [mt->win displayIfNeeded]; }
        }
    }
}

Application::Application(int& argc, char** argv) {
    (void)argc; (void)argv;
    g_app_ = this;
    @autoreleasepool {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
        // minimal menu bar: the app name menu with Quit (Cmd+Q) -> Application::quit()
        g_quitTarget = [[MQQuitTarget alloc] init];
        NSMenu* bar = [[NSMenu alloc] init];
        NSMenuItem* appItem = [[NSMenuItem alloc] init];
        [bar addItem:appItem];
        NSMenu* appMenu = [[NSMenu alloc] init];
        NSMenuItem* quitItem = [[NSMenuItem alloc] initWithTitle:@"Quit" action:@selector(mqQuit:) keyEquivalent:@"q"];
        [quitItem setTarget:g_quitTarget];
        [appMenu addItem:quitItem];
        [appItem setSubmenu:appMenu];
        [NSApp setMainMenu:bar];
        MQ_RELEASE(quitItem); MQ_RELEASE(appMenu); MQ_RELEASE(appItem); MQ_RELEASE(bar);
        [NSApp finishLaunching];                    // needed when running our own event loop
    }
}

Application::~Application() {
    Timer::deletePendingSingleShots();   // singleShots that never fired: freed, no leak at exit
    if (g_app_ == this) g_app_ = nullptr;
}

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"     // NSOpenGL* is deprecated but still works
void* platformChildCreate(Widget* top, int kind, void* owner) {
    MacTop* t = (MacTop*)top->nativeHandle();
    if (!t) return nullptr;
    MacChild* c = new MacChild();
    c->top = t;
    MQChildView* v = [[MQChildView alloc] initWithFrame:NSMakeRect(0, 0, 1, 1)];
    v->owner_ = owner;
    if (kind == 1) {
#ifdef MINIQT_OPENGL
        NSOpenGLPixelFormatAttribute at[] = { NSOpenGLPFADoubleBuffer, NSOpenGLPFAColorSize, 24, NSOpenGLPFADepthSize, 24, 0 };
        NSOpenGLPixelFormat* pf = [[NSOpenGLPixelFormat alloc] initWithAttributes:at];
        if (pf) { c->ctx = [[NSOpenGLContext alloc] initWithFormat:pf shareContext:nil]; MQ_RELEASE(pf); }
        if (!c->ctx) { fprintf(stderr, "miniqt: could not create an OpenGL context\n"); v->owner_ = nullptr; MQ_RELEASE(v); delete c; return nullptr; }
        [v setWantsBestResolutionOpenGLSurface:YES];
#else
        v->owner_ = nullptr; MQ_RELEASE(v); delete c; return nullptr;   // GLWidget needs -DMINIQT_OPENGL
#endif
    }
    c->view = v;
    [t->view addSubview:v];
    g_children.push_back(c);
    return c;
}
void platformChildPlace(void* child, const Rect& r, bool visible) {
    MacChild* c = (MacChild*)child;
    if (!c || c->dead) return;
    [c->view setFrame:NSMakeRect(r.x, r.y, std::max(1, r.w), std::max(1, r.h))];
    [c->view setHidden:!visible];
#ifdef MINIQT_OPENGL
    if (c->ctx && [c->ctx view] == c->view) [c->ctx update];
#endif
}
void platformChildDestroy(void* child) {
    MacChild* c = (MacChild*)child;
    if (!c) return;
    g_children.erase(std::remove(g_children.begin(), g_children.end(), c), g_children.end());
#ifdef MINIQT_OPENGL
    if (c->ctx) { if ([NSOpenGLContext currentContext] == c->ctx) [NSOpenGLContext clearCurrentContext]; [c->ctx clearDrawable]; MQ_RELEASE(c->ctx); }
#endif
    if (!c->dead) [c->view removeFromSuperview];
    c->view->owner_ = nullptr;
    MQ_RELEASE(c->view);
    delete c;
}
bool platformChildDead(void* child) { return !child || ((MacChild*)child)->dead; }
uintptr_t platformChildHandle(void* child) { return child ? (uintptr_t)(__bridge void*)((MacChild*)child)->view : 0; }
Size platformChildPixelSize(void* child, const Size& s) {
    MacChild* c = (MacChild*)child;
    if (!c || c->dead) return s;
    NSRect b = [c->view convertRectToBacking:[c->view bounds]];      // Retina: 2x the points
    return Size((int)b.size.width, (int)b.size.height);
}
bool platformGLMakeCurrent(void* child) {
#ifdef MINIQT_OPENGL
    MacChild* c = (MacChild*)child;
    if (!c || c->dead || !c->ctx) return false;
    if ([c->ctx view] != c->view) [c->ctx setView:c->view];
    [c->ctx makeCurrentContext];
    return true;
#else
    (void)child; return false;
#endif
}
void platformGLDoneCurrent(void*) {
#ifdef MINIQT_OPENGL
    [NSOpenGLContext clearCurrentContext];
#endif
}
void platformGLSwap(void* child) {
#ifdef MINIQT_OPENGL
    MacChild* c = (MacChild*)child;
    if (c && !c->dead && c->ctx) [c->ctx flushBuffer];
#else
    (void)child;
#endif
}
#ifdef MINIQT_OPENGL
struct MqGLSaved { NSOpenGLContext* ctx = nil; };
#endif
void* platformGLSaveCurrent() {
#ifdef MINIQT_OPENGL
    NSOpenGLContext* cur = [NSOpenGLContext currentContext];
    if (!cur) return nullptr;
    MqGLSaved* sv = new MqGLSaved();
    sv->ctx = cur;
#if !__has_feature(objc_arc)
    [cur retain];
#endif
    return sv;
#else
    return nullptr;
#endif
}
void platformGLRestoreCurrent(void* saved) {
#ifdef MINIQT_OPENGL
    MqGLSaved* sv = (MqGLSaved*)saved;
    if (!sv) return;
    if ([NSOpenGLContext currentContext] != sv->ctx) [sv->ctx makeCurrentContext];
    MQ_RELEASE(sv->ctx);
    delete sv;
#else
    (void)saved;
#endif
}
#pragma clang diagnostic pop

void platformWake() {                    // from any thread: an application-defined event wakes nextEventMatchingMask
    if (!NSApp) return;
    @autoreleasepool {
        NSEvent* ev = [NSEvent otherEventWithType:NSEventTypeApplicationDefined location:NSMakePoint(0, 0) modifierFlags:0
                                        timestamp:0 windowNumber:0 context:nil subtype:0 data1:0 data2:0];
        [NSApp postEvent:ev atStart:NO];
    }
}
void platformSetClipboard(const String& s) {
    @autoreleasepool {
        NSPasteboard* pb = [NSPasteboard generalPasteboard];
        [pb clearContents];
        NSString* t = [NSString stringWithUTF8String:s.toStdString().c_str()];
        [pb setString:(t ? t : @"") forType:NSPasteboardTypeString];
    }
}
String platformGetClipboard() {
    @autoreleasepool {
        NSString* t = [[NSPasteboard generalPasteboard] stringForType:NSPasteboardTypeString];
        return t ? String(std::string([t UTF8String])) : String();
    }
}

} // namespace mqt   (end of the Cocoa backend)

#endif /* __APPLE__ */

#ifndef MINIQT_NO_DEMO   /* define it to include miniqt.cpp in your own program */
/* ============================================================
 * 17. DEMO APPLICATION
 * ============================================================ */

using namespace mqt;

static String pad2(int v) {
    String s = String::number(v);
    return s.length() < 2 ? String("0") + s : s;
}

int main(int argc, char** argv) {
    Application app(argc, argv);

    /* ---- a few String ops before the GUI even shows ---- */
    String csv("mini,qt,style,gui");
    StringList parts = csv.split(",");
    String joined = parts.join(" | ");
    printf("miniqt string ops: %s -> %s\n", csv.c_str(), joined.c_str());
    printf("  upper=%s reversed=%s\n", csv.toUpper().c_str(), csv.reversed().c_str());

    Widget win;
    win.setWindowTitle("MiniQt demo — widgets, timers, string ops");
    win.resize(720, 580);
    auto* outer = new VBoxLayout(0); outer->setMargins(0); win.setLayout(outer);
    auto* menuBar = new MenuBar(); outer->addWidget(menuBar);
    auto* tabsBox = new VBoxLayout(0); tabsBox->setMargins(8); outer->addLayout(tabsBox, 1);
    auto* tabs = new TabWidget(); tabsBox->addWidget(tabs, 1);
    auto* basics = new Widget(); tabs->addTab(basics, "Basics");

    auto* root = new VBoxLayout(8);
    root->setMargins(12);
    basics->setLayout(root);

    auto* title = new Label("MiniQt: buttons, timers, checkboxes, string ops");
    root->addWidget(title);

    /* counter row */
    auto* row1 = new HBoxLayout(8);
    auto* counterLbl = new Label("Count: 0");
    auto* incBtn = new PushButton("Increment");
    row1->addWidget(counterLbl, 1);
    row1->addWidget(incBtn);
    root->addLayout(row1);

    int count = 0;
    connect(incBtn, &PushButton::clicked, [&] {
        counterLbl->setText(String("Count: %1").arg(++count));
    });

    /* checkbox + slider + progress */
    auto* enCheck = new CheckBox("Enable slider");
    enCheck->setChecked(true);
    root->addWidget(enCheck);

    auto* row2 = new HBoxLayout(8);
    auto* slider = new Slider();
    slider->setRange(0, 100);
    slider->setValue(30);
    auto* valLbl = new Label("30");
    row2->addWidget(slider, 1);
    row2->addWidget(valLbl);
    root->addLayout(row2);

    auto* prog = new ProgressBar();
    prog->setValue(30);
    root->addWidget(prog);

    slider->valueChanged.connect([&](int v) {
        valLbl->setText(String::number(v));
        prog->setValue(v);
    });
    enCheck->toggled.connect([&](bool on) { slider->setEnabled(on); });

    /* string ops row */
    auto* row3 = new HBoxLayout(8);
    auto* edit = new LineEdit();
    edit->setText("Hello, MiniQt");
    edit->setPlaceholderText("type something...");
    auto* revBtn = new PushButton("Reverse");
    auto* upBtn = new PushButton("UPPER");
    row3->addWidget(edit, 1);
    row3->addWidget(revBtn);
    row3->addWidget(upBtn);
    root->addLayout(row3);

    auto* opsLbl = new Label("");
    root->addWidget(opsLbl);

    auto doOps = [&] {
        String t = edit->text();
        opsLbl->setText(String("len=%1 | upper=%2 | contains \"mini\"=%3")
                        .arg(t.length())
                        .arg(t.toUpper())
                        .arg(t.contains("mini", true) ? "yes" : "no"));
    };
    doOps();
    revBtn->clicked.connect([&] { edit->setText(edit->text().reversed()); doOps(); });
    upBtn->clicked.connect([&] { edit->setText(edit->text().toUpper()); doOps(); });
    edit->editingFinished.connect([&](const String&) { doOps(); });

    /* radio buttons pick the progress bar colour */
    auto* row4 = new HBoxLayout(8);
    auto* rb = new RadioButton("Blue");   rb->setChecked(true);
    auto* rg = new RadioButton("Green");
    auto* ro = new RadioButton("Orange");
    row4->addWidget(rb); row4->addWidget(rg); row4->addWidget(ro);
    row4->addStretch(1);
    root->addLayout(row4);
    rb->toggled.connect([&](bool on) { if (on) prog->setColor(Color(47, 118, 224)); });
    rg->toggled.connect([&](bool on) { if (on) prog->setColor(Color(60, 170, 90)); });
    ro->toggled.connect([&](bool on) { if (on) prog->setColor(Color(235, 140, 40)); });

    /* timers row */
    auto* row5 = new HBoxLayout(8);
    auto* timerBtn = new PushButton("Start timer");
    auto* clockLbl = new Label("--:--:--");
    auto* aboutBtn = new PushButton("About");
    row5->addWidget(timerBtn);
    row5->addWidget(clockLbl);
    row5->addStretch(1);
    row5->addWidget(aboutBtn);
    root->addLayout(row5);

    Timer tick;
    timerBtn->clicked.connect([&] {
        if (tick.isActive()) { tick.stop(); timerBtn->setText("Start timer"); }
        else { tick.start(50); timerBtn->setText("Stop timer"); }
    });
    tick.timeout.connect([&] {
        int v = prog->value() + 1;
        if (v > 100) v = 0;
        prog->setValue(v);
        slider->setValue(v);
    });

    Timer clockTimer;
    clockTimer.start(1000);
    clockTimer.timeout.connect([&] {
        time_t now = time(nullptr);
        tm* t = localtime(&now);
        clockLbl->setText(String("%1:%2:%3")
                          .arg(pad2(t->tm_hour)).arg(pad2(t->tm_min)).arg(pad2(t->tm_sec)));
    });

    aboutBtn->clicked.connect([&] {
        MessageBox::show("About",
            "miniqt: single-file Qt-style toolkit demo. "
            "Widgets, layouts, timers and string ops, no external GUI deps.");
    });

    /* one-shot timer example */
    Timer::singleShot(800, [&] {
        title->setText("MiniQt: buttons, timers, checkboxes, string ops (ready!)");
    });

    /* ---- page 2: the widgets package ---- */
    auto* more = new Widget(); tabs->addTab(more, "More widgets");
    auto* grid = new GridLayout(8); grid->setMargins(12); more->setLayout(grid);
    auto* fruit = new ComboBox(); fruit->addItems(StringList() << "Apple" << "Banana" << "Cherry" << "Mango");
    auto* qty = new SpinBox(); qty->setRange(1, 99); qty->setSuffix(" pcs");
    auto* addBtn = new PushButton("Add to list");
    grid->addWidget(new Label("Fruit"), 0, 0); grid->addWidget(fruit, 0, 1); grid->addWidget(qty, 0, 2); grid->addWidget(addBtn, 0, 3);
    auto* list = new ListWidget();
    auto* notes = new TextEdit();
    notes->setPlainText("Multi-line text editor.\nSelect with the mouse or Shift+arrows;\nCtrl+C / Ctrl+V work with other programs.");
    grid->addWidget(list, 1, 0, 1, 2); grid->addWidget(notes, 1, 2, 1, 2);
    auto* work = new GroupBox("Background work (Thread)");
    auto* wl = new HBoxLayout(8); wl->setMargins(8); work->setLayout(wl);
    auto* workBtn = new PushButton("Count to 100 in a thread");
    auto* workBar = new ProgressBar(); workBar->setValue(0);
    wl->addWidget(workBtn); wl->addWidget(workBar, 1);
    grid->addWidget(work, 2, 0, 1, 4);
    auto* sa = new ScrollArea();
    auto* saInner = new Widget(); auto* sal = new VBoxLayout(4); sal->setMargins(6); saInner->setLayout(sal);
    for (int i = 1; i <= 15; ++i) sal->addWidget(new CheckBox(String("Option %1 (scroll with the wheel)").arg(i)));
    sa->setWidget(saInner);
    grid->addWidget(sa, 3, 0, 1, 4);
    grid->setRowStretch(1, 1); grid->setRowStretch(3, 1);
    grid->setColumnStretch(1, 1); grid->setColumnStretch(2, 1);

    addBtn->clicked.connect([&] {
        list->addItem(String("%1 x %2").arg(qty->value()).arg(fruit->currentText()));
        list->setCurrentRow(list->count() - 1);
    });
    list->itemActivated.connect([&](int r) { notes->append(String("double-clicked: %1").arg(list->item(r))); });

    Thread worker;
    workBtn->clicked.connect([&] {
        if (worker.isRunning()) return;
        workBtn->setEnabled(false);
        worker.start([&] {                       // this runs on its own thread: no widget calls here...
            for (int i = 1; i <= 100; ++i) {
                Thread::msleep(20);
                Application::post([&, i] { workBar->setValue(i); });   // ...they are posted to the GUI thread
            }
        });
    });
    worker.finished.connect([&] { workBtn->setEnabled(true); notes->append("thread finished"); });

    /* ---- menus: click them, or use the shortcuts ---- */
    Menu* fileMenu = menuBar->addMenu("File");
    fileMenu->addAction("Clear list", [&] { list->clear(); }, "Ctrl+L");
    fileMenu->addSeparator();
    fileMenu->addAction("Quit", [] { Application::quit(); }, "Ctrl+Q");
    Menu* viewMenu = menuBar->addMenu("View");
    viewMenu->addAction("Basics tab", [&] { tabs->setCurrentIndex(0); }, "Ctrl+1");
    viewMenu->addAction("More widgets tab", [&] { tabs->setCurrentIndex(1); }, "Ctrl+2");
    Menu* helpMenu = menuBar->addMenu("Help");
    helpMenu->addAction("About", [&] { aboutBtn->clicked.emit(); });

    win.show();
    return app.exec();
}
#endif /* MINIQT_NO_DEMO */
