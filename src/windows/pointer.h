#pragma once

namespace tf {

// Clip and visibility belong to the GUI thread. ShowCursor is a counter:
// undo exactly our own changes, including when the pointer was already hidden.
template<class Cursor>
class PlayingPointer {
public:
    explicit PlayingPointer(Cursor &cursor) : cursor(cursor) {}
    ~PlayingPointer() { release(); }
    PlayingPointer(const PlayingPointer &) = delete;
    PlayingPointer &operator=(const PlayingPointer &) = delete;

    bool active() const { return hides != 0; }
    bool take() {
        if (active()) return true;
        if (!cursor.pin()) return false;
        do {
            ++hides;
        } while (cursor.show(false) >= 0);
        return true;
    }
    void release() {
        if (!active()) return;
        cursor.unpin();
        while (hides) {
            cursor.show(true);
            --hides;
        }
    }

private:
    Cursor &cursor;
    int hides = 0;
};

}
