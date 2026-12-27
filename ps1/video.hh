/*

MIT License

Copyright (c) 2026 PCSX-Redux authors

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

*/

// Draws the two image planes of a CD-i picture with the GPU. Each plane is an
// 8 bits per pixel texture with one row for each line of the screen. A row is
// copied again when the program wrote to its memory, or when the line shows
// another part of memory than before. Run-length lines are unpacked for that,
// in groups of up to eight.

#pragma once

#include <stdint.h>

#include "os/display.hh"
#include "psyqo/gpu.hh"

namespace video {

constexpr int c_width = 384, c_height = 240;

struct Stats {
    uint32_t rows, runs;
    uint32_t unpacking;  // scanlines, only with STATS
};

class Renderer final : public cdi::Display::Sink {
  public:
    explicit Renderer(psyqo::GPU& gpu) : m_gpu(gpu) {}
    // Around one System::field().
    void begin();
    void end();
    Stats stats;
    // Rows of 192 halfwords. A row of 15 bits per pixel takes two of them, and
    // goes to two places.
    static constexpr int c_groups = 4, c_groupRows = 24, c_directRows = c_groupRows / 2;

  private:
    void lines(const cdi::Display&, int first, int last) override;
    uint32_t behind(int plane) override { return m_behind[plane]; }
    bool again(const cdi::Display&) override;
    bool pixelsChanged(const cdi::Display&) const;
    void copyRows(const cdi::Display&, int plane, int first, int last);
    void unpackRows(const cdi::Display&, int plane, int first, int last);
    int unchanged(const cdi::Display&, int plane, int first, int last, uint32_t flag, const uint32_t* extra, unsigned hold);
    void skipRows(const cdi::Display&, int plane, int first, int last);
    uint32_t clut(const cdi::Display&, int plane, bool unmasked);
    bool prepare(const cdi::Display&, int plane, int first, int last);
    // A plane in a run of lines, and the words for the GPU that stay the same in it.
    struct Layer {
        int plane;
        uint8_t how;  // its transparency
        unsigned list;
        uint32_t color, colors;
        struct {
            uint32_t texture;
            int left, right;
        } half[2];
    };
    void draw(const Layer&, int first, int last, int left, int right, int factor);
    bool canMask(const cdi::Display&, int first, int last, int back, int front) const;
    void drawMasked(const cdi::Display&, const Layer* layers, int first, int last);
    // For writing a list quickly: the free room in its last node.
    struct Pen {
        uint32_t *at, *end;
        unsigned list;
    };
    bool turn(Pen&);
    uint32_t* newNode(unsigned list);
    void endNode(unsigned list, const uint32_t* end);
    void startLists();
    uint32_t* reserve(unsigned list, unsigned words);

    // A piece of the list for the GPU.
    struct Node {
        uintptr_t head;
        uint32_t words[12];
        uint16_t count;
        int16_t next;  // of the same list
        size_t getActualFragmentSize() const { return count; }
    };
    static constexpr unsigned c_nodes = 640, c_nodeWords = 12, c_cluts = 128;
    // What the GPU has to do is sorted into lists, one behind the other, so that it
    // changes its texture page only a few times: the backdrop, the left and the right
    // page of the plane in the back, and the same for the one in front. The others are
    // for drawMasked(): the holes, two for spans with another brightness, two for the
    // whole plane in front, and the end of the mask.
    enum { c_backdrop = 0, c_back = 1, c_front = 3, c_holes = 5, c_spans = 6, c_whole = 8, c_unmask = 10, c_lists };
    struct List {
        int first, last;      // nodes
        uint32_t mode;        // the last texture page command
        uint32_t* rectangle;  // the last one
    } m_lists[2][c_lists];  // for each frame
    // Whether the lists of a frame are for tables and pixels that had not changed. Not
    // after the first such field: what a table sets at the bottom still counts at the top.
    bool m_settled[2] = {false, false};
    bool m_same, m_resend, m_started;
    psyqo::GPU& m_gpu;
    Node m_buffers[2][c_nodes];
    unsigned m_node, m_clut[2];
    uint32_t m_clutVersion[2];
    uint32_t m_clutKept[2][2];  // version of the first one, for each frame and plane
    // What the texture has in each row: the address of a plain line; for run-length
    // lines the one of their group, with the size of the group in the first
    // row and the distance from that one in the others; for a DYUV line its address
    // with bit 30, and the start values in m_end.
    uint32_t m_shown[2][c_height];
    uint32_t m_end[2][c_height];  // where a group ends, in its first row
    // The row of the texture that a line is drawn from. Every line takes the next free
    // one, or the one of the line above if that shows the same pixels: coarse
    // pictures repeat their lines this way.
    uint8_t m_row[2][c_height];
    int m_rowsUsed[2];
    bool m_repeats;  // in the current run of lines
    bool repeated(const cdi::Display&, int plane, int first, int y);
    uint16_t m_hold[2][c_height];  // the pixel hold and repeat factors
    uint32_t m_behind[2];

    // Groups of rows on their way to video memory. They go there in the
    // background, as soon as the GPU is done with the frame before. Every
    // transfer takes about two scanlines more than its pixels do.
    struct Group {
        int16_t plane, y, rows;
        bool direct;
        volatile bool busy;  // being filled, or waiting, or on its way
    } m_groups[c_groups];
    int8_t m_open[2] = {-1, -1};  // the ones that are being filled
    uint8_t m_queue[c_groups];
    bool m_right = false;  // the right half of a direct one is on its way
    volatile unsigned m_in, m_out;  // counts groups, all of them since the start
    volatile bool m_sending;
    uint32_t* room(int plane, int y, int rows, bool direct);
    void close(int plane);
    void decodeRows(const cdi::Display&, int plane, int first, int last);
    void send();
    void start();
    void drain();
};

// 384 pixels for each line, centered. psyqo's widest mode at this pixel clock is 368.
void widen(psyqo::GPU&);

}  // namespace video
