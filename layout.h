// layout.h - row arithmetic for the toolbars, free of Win32 so the headless tests can
// exercise widths the window itself refuses: it will not shrink below its minimum, so
// these are the only places the tight cases can be checked.
#pragma once

namespace kopac {

// `count` equal cells across `cw` with `gap` between them, none wider than `maxW`; they
// keep shrinking when even the natural width does not fit instead of running past the
// right edge of the row
inline int RowCellWidth(int cw, int count, int gap, int maxW) {
    if (count <= 0) return 0;
    int fit = (cw - gap * (count - 1)) / count;
    if (fit > maxW) fit = maxW;
    return fit > 0 ? fit : 0;
}

// the server row: port, GPU toggle, Start, Stop and Chat UI keep their proportions on the
// right and the model combo takes what is left; a window too narrow for that shrinks all
// five together, so the row still ends exactly at the right edge and nothing overlaps
struct ServerRow {
    int model, port, toggle, start, stop, chat, gap;

    int Span() const { return model + gap + port + gap + toggle + gap + start + gap + stop + gap + chat; }
};

inline ServerRow ServerRowLayout(int cw, int gap, int modelMin, int port, int toggle, int start, int stop,
                                 int chat) {
    int controls = port + toggle + start + stop + chat;
    int room = cw - modelMin - gap * 5;
    if (room < 0) room = 0;
    if (controls > room && controls > 0) {
        float k = (float)room / (float)controls;
        port = (int)(port * k);
        toggle = (int)(toggle * k);
        start = (int)(start * k);
        stop = (int)(stop * k);
        chat = (int)(chat * k);
        controls = port + toggle + start + stop + chat;
    }
    ServerRow r{};
    r.gap = gap;
    r.port = port;
    r.toggle = toggle;
    r.start = start;
    r.stop = stop;
    r.chat = chat;
    r.model = cw - controls - gap * 5;
    if (r.model < 0) r.model = 0;
    return r;
}

// ---------------------------------------------------------------- the Agents page
// The right-hand column of the Agents page: the sub-agent list, the plan card under it, the
// transcript, and the three rows of controls that send. Kept free of Win32 and of the window's
// state, so the headless tests can check the column at the default client size and at the
// 980x640 minimum, where a height too small for the card would otherwise let the transcript
// run into the buttons under it.
struct AgentsColumnBox {
    int Left = 0, Top = 0, Width = 0, Height = 0;
    int Right() const { return Left + Width; }
    int Bottom() const { return Top + Height; }
    bool Empty() const { return Width <= 0 || Height <= 0; }
};

struct AgentsColumn {
    AgentsColumnBox list, details, log, task;
    AgentsColumnBox turn[3];     // Assign task, Message, Stop
    AgentsColumnBox manage[2];   // New agent, Delete
    int subX = 0, subW = 0;
    int logCaptionY = 0;

    // The boxes in the order the page paints them, so a test can walk the list instead of
    // naming every pair (and missing one).
    int Boxes(AgentsColumnBox* out, int cap) const {
        const AgentsColumnBox all[9] = {list, details, log, task, turn[0], turn[1], turn[2], manage[0], manage[1]};
        int n = 0;
        for (int i = 0; i < 9 && n < cap; ++i) out[n++] = all[i];
        return n;
    }
};

// `scale` is the window's DPI scale in percent (100 = the design units below). `taskRowY` is
// the row the task field sits on, which the window keeps level with the API key field; the
// column grows upward from there. Boxes are stacked one after the other, so a height too small
// for everything shrinks them instead of letting them overlap.
inline AgentsColumn AgentsColumnLayout(int x, int y0, int cw, int taskRowY, int scale) {
    const auto A = [scale](int v) { return (v * scale + 50) / 100; };
    AgentsColumn col;
    const int gap = A(14);
    const int half = (cw - gap) / 2;
    col.subX = x + half + gap;
    col.subW = cw - half - gap;

    const int buttonH = A(30);
    const int turnRowY = taskRowY - A(36);
    const int manageRowY = turnRowY - A(36);
    const int bottomY = manageRowY - A(10);

    col.task = {col.subX, taskRowY, col.subW, buttonH};
    col.turn[0] = {col.subX, turnRowY, A(104), buttonH};
    col.turn[1] = {col.subX + A(110), turnRowY, A(88), buttonH};
    col.turn[2] = {col.subX + A(204), turnRowY, A(64), buttonH};
    col.manage[0] = {col.subX, manageRowY, A(96), buttonH};
    col.manage[1] = {col.subX + A(102), manageRowY, A(84), buttonH};

    const int listTop = y0 + A(18);
    const int captionGap = A(22);   // list -> plan card
    const int logGap = A(26);       // plan card -> transcript
    const int logMin = A(28);
    const int detailsH = A(116);

    int listH = bottomY - listTop - captionGap - detailsH - logGap - logMin;
    if (listH > A(200)) listH = A(200);   // three rows of S(62) fit whole
    if (listH < A(64)) listH = A(64);
    if (listH < 0) listH = 0;
    col.list = {col.subX, listTop, col.subW, listH};

    int y = col.list.Bottom() + captionGap;
    const int cardRoom = bottomY - logGap - logMin - y;
    const int cardH = detailsH < cardRoom ? detailsH : (cardRoom > 0 ? cardRoom : 0);
    col.details = {col.subX, y, col.subW, cardH};

    y = col.details.Bottom() + logGap;
    col.logCaptionY = y - A(20);
    const int logH = bottomY - y;
    col.log = {col.subX, y, col.subW, logH > 0 ? logH : 0};
    return col;
}

}  // namespace kopac
