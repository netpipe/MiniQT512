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

#ifdef __APPLE__
#  ifndef __OBJC__
#    error "macOS: compile as Objective-C++:  clang++ -x objective-c++ miniqt.cpp -framework Cocoa"
#  endif
#  import <Cocoa/Cocoa.h>
#else
#  include <X11/Xlib.h>
#  include <X11/Xutil.h>
#  include <X11/keysym.h>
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
    Key_Enter, Key_Tab, Key_Escape
};

struct KeyEvent {
    Key key = Key_Unknown;
    uint32_t ch = 0;     // unicode char if printable
    bool shift = false;
};

struct MouseEvent {
    int x = 0, y = 0;    // widget-local
    int button = 0;      // 1 left, 2 middle, 3 right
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
    virtual Size sizeHint() const { return Size(100, 24); }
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
    bool enabled_ = true, focusable_ = false;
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
    Size sizeHint() const {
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
inline void Widget::relayout() { if (layout_) layout_->apply(rect()); }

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
        text_ = t; cur_ = text_.length(); scroll_ = 0; ensureCaret(); update();
        if (changed) textChanged.emit(text_);
    }
    String text() const { return text_; }
    void setPlaceholderText(const String& t) { ph_ = t; update(); }
    Size sizeHint() const override { return Size(160, Application::fontHeight() + 10); }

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
            p.setPen(isEnabled() ? T->text : T->disabledText);
            p.drawText(5, ty, vis);
        }
        if (hasFocus() && isEnabled()) {
            int cx = 5 + Application::measureText(text_.mid(scroll_, cur_ - scroll_)).w;
            p.drawLine(cx, ty - 1, cx, ty + Application::fontHeight() + 1);
        }
        p.popClip();
    }
    void mousePressEvent(MouseEvent& e) override {
        if (!isEnabled()) return;
        setFocus();
        setCaretFromX(e.x);
        update();
    }
    void keyPressEvent(KeyEvent& e) override {
        if (!isEnabled()) return;
        bool used = true;
        int len = text_.length();
        String before = text_;
        switch (e.key) {
        case Key_Backspace:
            if (cur_ > 0) { text_ = text_.left(cur_ - 1) + text_.mid(cur_); --cur_; }
            break;
        case Key_Delete:
            if (cur_ < len) text_ = text_.left(cur_) + text_.mid(cur_ + 1);
            break;
        case Key_Left:  if (cur_ > 0) --cur_; break;
        case Key_Right: if (cur_ < len) ++cur_; break;
        case Key_Home:  cur_ = 0; break;
        case Key_End:   cur_ = len; break;
        case Key_Enter:
            editingFinished.emit(text_);
            break;
        default:
            if (e.ch >= 32) {
                text_ = text_.left(cur_) + String::fromCodepoint(e.ch) + text_.mid(cur_);
                ++cur_;
            } else used = false;
        }
        if (used) { ensureCaret(); update(); }
        if (text_ != before) textChanged.emit(text_);   // was declared but never emitted
    }
    Signal<const String&> textChanged;
    Signal<const String&> editingFinished;

private:
    String text_, ph_;
    int cur_ = 0, scroll_ = 0;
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

void Application::forgetWidget(Widget* w) {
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
    Point lp;
    Widget* w = top->childAt(x, y, &lp);
    if (!w) { pressed_ = nullptr; return; }
    if (w->isFocusable()) setFocus(w);
    pressed_ = w;
    MouseEvent me; me.x = lp.x; me.y = lp.y; me.button = button;
    w->mousePressEvent(me);
}

void Application::deliverMove(Widget* top, int x, int y) {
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
}

void Application::deliverRelease(Widget* top, int x, int y, int button) {
    (void)top;
    if (!pressed_) return;
    Point base = pressed_->posInWindow();
    MouseEvent me; me.x = x - base.x; me.y = y - base.y; me.button = button;
    Widget* w = pressed_;
    pressed_ = nullptr;
    w->mouseReleaseEvent(me);
}

void Application::deliverKey(Widget* top, const KeyEvent& ke) {
    if (blockedByModal(top)) return;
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
        XSetInputFocus(x11::dpy, e.xbutton.window, RevertToParent, CurrentTime);
        deliverPress(w, e.xbutton.x, e.xbutton.y, e.xbutton.button);
        break;
    case ButtonRelease:
        if (w) deliverRelease(w, e.xbutton.x, e.xbutton.y, e.xbutton.button);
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
        deliverKey(w, ke);
        break;
    }
    case ClientMessage:
        if (w && (Atom)e.xclient.data.l[0] == x11::wmDelete) requestClose(w);
        break;
    case LeaveNotify:
        // clears hover; not while a button is held (a slider drag would jump to the start)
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
    fireTimers();
    if (!x11::dirty.empty()) {                 // paint everything that changed, once
        auto list = x11::dirty; x11::dirty.clear();
        for (Widget* t : list) x11::paintNow(t);
        XFlush(x11::dpy);
    }
    if (!quit_ && !XPending(x11::dpy)) {
        long long t = nextTimerMs();
        fd_set fds; FD_ZERO(&fds); FD_SET(xfd_, &fds);
        if (t < 0) {
            select(xfd_ + 1, &fds, nullptr, nullptr, nullptr);
        } else {
            timeval tv;
            tv.tv_sec = t / 1000;
            tv.tv_usec = (t % 1000) * 1000;
            select(xfd_ + 1, &fds, nullptr, nullptr, &tv);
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
}

Application::~Application() {
    Timer::deletePendingSingleShots();   // singleShots that never fired: freed, no leak at exit
    if (g_app_ == this) g_app_ = nullptr;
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
- (void)mouseExited:(NSEvent*)e {
    (void)e;
    if ([NSEvent pressedMouseButtons] == 0 && mqt::Application::instance())
        mqt::Application::instance()->deliverMove(w_, -1, -1);   // clears hover
}

- (void)keyDown:(NSEvent*)e {
    mqt::KeyEvent ke;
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
    default: {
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
    if (mods & NSEventModifierFlagCommand) return;        // Cmd+key = menu shortcuts (Cmd+Q is in the menu)
    if (mqt::Application::instance()) mqt::Application::instance()->deliverKey(w_, ke);
}
@end

namespace mqt {

struct MacTop { NSWindow* win; MQView* view; MQWinDelegate* delegate; };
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
        fireTimers();
        if (quit_) return;
        long long t = nextTimerMs();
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
            if (mt && w->isVisible()) [mt->win displayIfNeeded];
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

} // namespace mqt   (end of the Cocoa backend)

#endif /* __APPLE__ */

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
    win.resize(600, 460);

    auto* root = new VBoxLayout(8);
    root->setMargins(12);
    win.setLayout(root);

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

    win.show();
    return app.exec();
}