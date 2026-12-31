// The caret, the selection and the undo steps of the text being typed. The characters are the text shape's own.
// Pure logic without a window. After insert, erase and undo the shape needs a ShapeUpdate.
#pragma once
#include "tools/tool.h"

enum TextMove { TEXT_LEFT, TEXT_RIGHT, TEXT_WORD_LEFT, TEXT_WORD_RIGHT, TEXT_HOME, TEXT_END, TEXT_UP, TEXT_DOWN,
                TEXT_TOP, TEXT_BOTTOM };

class TextEdit {
public:
    Shape* text = nullptr;       // the shape being typed, null when nobody types
    int caret = 0, anchor = 0;   // the selection lies between them

    void open(Shape* s);         // caret at the end
    void close();
    bool selected() const { return caret != anchor; }
    int from() const { return caret < anchor ? caret : anchor; }
    int to() const { return caret < anchor ? anchor : caret; }

    bool insert(const wchar_t* t, int n);        // replaces the selection
    void erase(int dir, bool word);              // the selection, else what is before (-1) or after (1) the caret
    void move(TextMove kind, bool extend);
    void select(int a, int b);
    void selectWord(int at);
    int hit(POINT p) const;                      // the caret position closest to p
    bool undo(bool redo);

    RECT caretRect(int at) const;
    int selectionRects(RECT* out, int max) const;   // one per line

private:
    struct Step {
        wchar_t* text;
        int len, caret, anchor;
    };
    static const int kSteps = 100;
    Step steps[kSteps] = {};     // steps[0..at) can be undone, steps(at..count) redone; steps[at] is filled by undo
    int at = 0, count = 0;
    int wish = -1;               // where up and down want to go, from the shape's left edge: short lines do not change it
    int typing = 0;              // what the last step was: 1 typed letters, -1 erased some. More of it joins that step

    void keep(int kind);
    bool store(Step* s) const;
    void restore(const Step& s);
    void place(int i);
    int kindBefore(int i) const;
    int word(int i, int dir) const;
    int lineStart(int i) const;
    int lineEnd(int i) const;
};
