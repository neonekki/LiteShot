#include "tools/textedit.h"

void TextEdit::open(Shape* s)
{
    close();
    text = s;
    caret = anchor = s->len;
}

void TextEdit::close()
{
    for (Step& s : steps) {
        if (s.text) HeapFree(GetProcessHeap(), 0, s.text);
        s = {};
    }
    text = nullptr;
    caret = anchor = at = count = typing = 0;
    wish = -1;
}

// ---- positions ----

// 0 space, 1 letters and digits, 2 the rest
static int Kind(wchar_t c)
{
    return c == L' ' || c == L'\n' || c == L'\t' || c == 0xA0 ? 0 : IsCharAlphaNumericW(c) || c == L'_' || c >= 0xD800 ? 1 : 2;
}

int TextEdit::kindBefore(int i) const { return i > 0 ? Kind(text->text[TextStep(text, i, -1)]) : 0; }

int TextEdit::word(int i, int dir) const
{
    if (dir < 0) {
        while (i > 0 && !kindBefore(i)) i = TextStep(text, i, -1);
        for (const int k = kindBefore(i); k && kindBefore(i) == k; ) i = TextStep(text, i, -1);
    } else {
        for (const int k = i < text->len ? Kind(text->text[i]) : 0; k && i < text->len && Kind(text->text[i]) == k; )
            i = TextStep(text, i, 1);
        while (i < text->len && !Kind(text->text[i])) i = TextStep(text, i, 1);
    }
    return i;
}

int TextEdit::lineStart(int i) const
{
    while (i > 0 && text->text[i - 1] != L'\n') i--;
    return i;
}

int TextEdit::lineEnd(int i) const
{
    while (i < text->len && text->text[i] != L'\n') i++;
    return i;
}

RECT TextEdit::caretRect(int i) const { return TextCaretRect(text, i); }

int TextEdit::hit(POINT p) const { return TextHit(text, p); }

int TextEdit::selectionRects(RECT* out, int max) const
{
    int n = 0;
    for (int i = from(); text && i < to() && n < max; ) {
        const int end = lineEnd(i) < to() ? lineEnd(i) : to();
        const RECT a = caretRect(i), b = caretRect(end);
        // A selected line break shows as a bit of selection behind the line.
        const int tail = end < to() ? text->fontPx / 4 : 0;
        // shortcut: one box per line, also where part of a line runs right to left; one per run if that ever matters
        out[n++] = RECT{ a.left < b.left ? a.left : b.left, a.top, (a.left < b.left ? b.left : a.left) + tail, a.bottom };
        i = end + 1;
    }
    return n;
}

// ---- moving ----

void TextEdit::select(int a, int b)
{
    anchor = a;
    caret = b;
    typing = 0;
    wish = -1;
}

void TextEdit::selectWord(int i)
{
    int a = i, b = i;
    const wchar_t* t = text->text;
    const int k = i < text->len && t[i] != L'\n' ? Kind(t[i]) : kindBefore(i);
    while (a > 0 && t[a - 1] != L'\n' && kindBefore(a) == k) a = TextStep(text, a, -1);
    while (b < text->len && t[b] != L'\n' && Kind(t[b]) == k) b = TextStep(text, b, 1);
    select(a, b);
}

void TextEdit::move(TextMove kind, bool extend)
{
    int to_ = caret, x = -1;
    switch (kind) {
    case TEXT_LEFT: to_ = selected() && !extend ? from() : TextStep(text, caret, -1); break;
    case TEXT_RIGHT: to_ = selected() && !extend ? to() : TextStep(text, caret, 1); break;
    case TEXT_WORD_LEFT: to_ = word(caret, -1); break;
    case TEXT_WORD_RIGHT: to_ = word(caret, 1); break;
    case TEXT_HOME: to_ = lineStart(caret); break;
    case TEXT_END: to_ = lineEnd(caret); break;
    case TEXT_TOP: to_ = 0; break;
    case TEXT_BOTTOM: to_ = text->len; break;
    case TEXT_UP:
    case TEXT_DOWN: {
        const RECT k = caretRect(caret);
        const int left = text->pts[0].x;
        x = wish < 0 ? k.left - left : wish;
        if (kind == TEXT_UP) to_ = lineStart(caret) ? hit(POINT{ left + x, k.top - 1 }) : 0;
        else to_ = lineEnd(caret) < text->len ? hit(POINT{ left + x, k.bottom + 1 }) : text->len;
        break;
    }
    }
    select(extend ? anchor : to_, to_);
    wish = x;
}

// ---- changing ----

bool TextEdit::store(Step* s) const
{
    wchar_t* t = (wchar_t*)HeapAlloc(GetProcessHeap(), 0, (SIZE_T)(text->len + 1) * sizeof(wchar_t));
    if (!t) return false;
    if (text->len) CopyMemory(t, text->text, (SIZE_T)text->len * sizeof(wchar_t));
    t[text->len] = 0;
    if (s->text) HeapFree(GetProcessHeap(), 0, s->text);
    *s = { t, text->len, caret, anchor };
    return true;
}

// Remembers the text as it is before a change. kind 0: the change is a step of its own.
void TextEdit::keep(int kind)
{
    if (kind && kind == typing && !selected()) return;
    typing = kind;
    for (int i = at; i < count; i++) {   // a change after an undo ends the redo steps
        if (steps[i].text) HeapFree(GetProcessHeap(), 0, steps[i].text);
        steps[i] = {};
    }
    if (at == kSteps - 1) {   // one place stays free for the state undo leaves
        HeapFree(GetProcessHeap(), 0, steps[0].text);
        MoveMemory(steps, steps + 1, (kSteps - 1) * sizeof(Step));
        steps[kSteps - 1] = {};
        at--;
    }
    if (store(&steps[at])) at++;
    count = at;
}

void TextEdit::restore(const Step& s)
{
    text->len = 0;
    ShapeAppendText(text, s.text, s.len);
    caret = s.caret < text->len ? s.caret : text->len;
    anchor = s.anchor < text->len ? s.anchor : text->len;
    typing = 0;
    wish = -1;
}

bool TextEdit::undo(bool redo)
{
    if (redo ? at + 1 >= count : at == 0) return false;
    if (!redo && at == count) {
        if (!store(&steps[at])) return false;
        count = at + 1;
    }
    at += redo ? 1 : -1;
    restore(steps[at]);
    return true;
}

// The caret after a change of the text.
void TextEdit::place(int i)
{
    caret = anchor = i;
    wish = -1;
}

bool TextEdit::insert(const wchar_t* t, int n)
{
    if (n <= 0) return false;
    // Every word is one undo step, with the space before it.
    if (typing == 1 && n == 1 && !Kind(t[0]) && caret > 0 && Kind(text->text[caret - 1])) typing = 0;
    keep(n == 1 && t[0] != L'\n' ? 1 : 0);
    const int a = from(), cut = to() - a, old = text->len;
    if (!ShapeAppendText(text, t, n)) return false;   // makes the room; the characters then move to their place
    MoveMemory(text->text + a + n, text->text + a + cut, (SIZE_T)(old - a - cut) * sizeof(wchar_t));
    CopyMemory(text->text + a, t, (SIZE_T)n * sizeof(wchar_t));
    text->len = old - cut + n;
    text->text[text->len] = 0;
    place(a + n);
    return true;
}

void TextEdit::erase(int dir, bool wholeWord)
{
    int a = from(), b = to();
    if (a == b) {
        const int other = wholeWord ? word(caret, dir) : TextStep(text, caret, dir);
        a = other < caret ? other : caret;
        b = other < caret ? caret : other;
        if (a == b) return;
    }
    keep(selected() || wholeWord ? 0 : -1);
    MoveMemory(text->text + a, text->text + b, (SIZE_T)(text->len - b) * sizeof(wchar_t));
    text->len -= b - a;
    text->text[text->len] = 0;
    place(a);
}
