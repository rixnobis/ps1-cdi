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

// One OS-9 process and the system calls it makes, answered natively.

#pragma once

#include <stdint.h>

#include "m68k/bus.hh"
#include "m68k/m68k.hh"
#include "os/calls.hh"
#include "os/display.hh"

namespace cdi {

typedef m68k::GuestBus Guest;

// What the system needs from the machine it runs on.
struct Platform {
    // Text the program writes to its terminal. Lines end in '\n'.
    virtual void print(const char* text, uint32_t length) = 0;
    // One line of the loader's own: the call trace, and why a program stopped.
    virtual void note(const char* line) = 0;
    // A line only for the debug output.
    virtual void log(const char* line) { note(line); }
    // Hundredths of a second since the start.
    virtual uint32_t ticks() = 0;
    // The buttons of a pointing device, button 1 in bit 0, and how far it moved
    // since the last call, in high resolution pixels (half of a normal one).
    virtual uint32_t pointer(unsigned device, int& dx, int& dy) = 0;

    // The disc drive. After seek() it reads from that sector on, and goes as far
    // ahead as it has room. sector() is the next one of them: 4 bytes of
    // header, 8 of subheader, and the data, at an address that can be divided
    // by four. It is null while the drive is not that far, and stays the same
    // until next(). driveFailed() is for one that will never come. With `slow`
    // they have to come at the speed of a player, 75 in a second.
    virtual void seek(uint32_t, bool slow) {}
    virtual const uint8_t* sector() { return nullptr; }
    virtual void next() {}
    virtual bool driveFailed() { return true; }
    // What the matter is then, in words. Makes notes of it.
    virtual void driveTrouble() {}

    // A sector of sound to be heard after the ones before: 18 groups of 128 bytes, and
    // the byte of its subheader that says what kind. silence() ends it at once.
    virtual void sound(const uint8_t*, uint8_t coding) {}
    virtual void silence() {}
    // How much quieter it gets on its way from left to left, left to right, right to right and right
    // to left, from the highest byte down: decibels, and from 128 on nothing is heard.
    virtual void attenuation(uint32_t) {}
};

class System {
  public:
    enum class Status : uint8_t {
        Running,  // used up its instructions
        Waiting,  // blocked in a call; run() again after a field
        Exited,   // F$Exit, with exitCode()
        Stopped,  // something this system can't do; a note says what
    };

    // The registers are the caller's, who may have fast memory for them.
    System(Platform& platform, m68k::State& cpu) : m_platform(platform), m_cpu(cpu) {}

    // Guest memory is [low, low + size); it has to be set up before load().
    // Takes a program module, checks it and does what F$Fork does. Returns an
    // OS-9 error code.
    uint16_t load(const uint8_t* module, uint32_t size, const char* parameters = "");
    // The same with the program that is named on the disc in the drive. That
    // takes a while, during run(). With a name it is another one from that disc.
    void insert(const char* program = nullptr);
    Status run(int32_t instructions);
    // Has to be called once for every field of video. Hands the picture to the
    // sink, if the program shows one.
    void field(Display::Sink&);
    // For a field that there was no time to draw: the display has shown the picture before once
    // more, and its interrupts have come. Without that a program would count too few of them.
    void missedField();
    bool shown() const { return m_shown; }
    bool stopped() const { return m_stopped; }
    // Lines of the television: 280 for a 625-line one, 240 for 525. Set it
    // before load().
    void lines(int count) { m_lines = count; }

    // Writes down what happened last.
    void blackBox(const char* why);
    uint32_t boxes() const { return m_boxes; }  // so many were written
    const Display& display() const { return m_display; }
    void trace(bool on) { m_trace = on; }
    uint32_t exitCode() const { return m_exitCode; }
    const m68k::State& cpu() const { return m_cpu; }
    uint32_t calls() const { return m_calls; }
    uint32_t instructions() const { return m_instructions; }
    // How often a play had to wait for a buffer, and for how many hundredths of a second in all.
    uint32_t holds() const { return m_holds; }
    uint32_t heldTime() const { return m_heldTime; }

  private:
    typedef uint16_t Error;

    struct Block {
        uint32_t at, size;
        bool used;
        uint16_t owner;  // a process, or 0
    };
    struct File {
        char name[29];
        bool used;
        uint8_t attributes;
        uint32_t at, size, room;  // the contents, in m_nvr
    };
    enum class Kind : uint8_t { Closed, Terminal, File, Files, Video, Pointer, Disc, Audio };
    struct Path {
        Kind kind;
        uint8_t mode;
        uint8_t file;  // or which pointing device
        uint32_t position;
        // On the disc: where the file is, and which sectors are its own.
        uint32_t start, size, channels;
        uint32_t foreign;  // sectors of other files that were in between
        uint8_t number, keep, leave;  // of an interleaved file: so many are its own, so many not
        bool directory, raw;
        uint8_t links;  // so many path numbers of processes are this one
    };
    enum class Wait : uint8_t { Nothing, Until, Event, Call, Boot, Child, Dead };
    struct Play {
        Path* path;  // null when there is none
        uint32_t control, sector, first, began;
        uint32_t held;  // since when the next sector waits for a buffer, or 0
        bool paused;
        uint16_t owner;
    };
    // Of sound, see sound.cpp.
    struct Map {
        uint32_t at;  // 0 when free
        uint16_t sectors, first, last, loops;
        uint8_t level, coding;
    };
    struct Output {
        Map* map;  // null when none plays
        uint32_t status, sector, loops, now;
        uint32_t next;  // when the sector after this one is due, in 7500ths of a second
        uint8_t coding;
        uint16_t owner;
    };
    struct ModuleFile {
        uint32_t at, size;  // with one module or more, 32 at most
        uint32_t hidden;    // one bit for each that another one has replaced
        uint16_t links;
    };
    static constexpr unsigned c_signals = 32, c_paths = 32, c_others = 5, c_traps = 16;
    // What a process has linked to one of its TRAP instructions.
    struct Trap {
        enum Kind : uint8_t { None, Module, Math, Library } kind;
        uint32_t module, data;  // the module, and the memory it was given or 0
    };
    static constexpr uint8_t c_closed = 0xff;
    struct Process {
        m68k::State cpu;  // while it is not awake
        uint16_t id;      // 0 for none
        uint16_t parent;  // 0 when that one is gone
        uint16_t priority, age, status;
        Wait wait;
        bool queued;     // it could run, and waits for its turn
        bool killed;
        bool line;       // the display has reached a line with an interrupt since the wait began
        uint32_t tried;  // when a call was last made again
        bool awake;     // by a signal that does only that
        bool forever;   // a sleep without an end
        uint16_t call;  // the one that has to be made again
        uint32_t module, until, handler, data;
        uint32_t base;  // of its memory
        uint32_t signals, masked;
        uint16_t queue[c_signals];
        unsigned working, execution;  // the current directories
        uint8_t path[c_paths];        // in m_open
        Trap trap[c_traps];           // the one of number 0 is never used
        // Of a call that has to be made again, while another process runs. See the members of these names.
        Path boot;
        uint32_t progress, work, searched, loaded, room;
    };
    struct Table {
        uint32_t at;  // 0 when free
        uint16_t count;
        uint8_t plane;
        bool lines, high;
    };
    struct Alarm {
        uint32_t id, due, period;  // in hundredths of a second; the period is 0 for one that comes once
        uint16_t signal, owner;    // no owner when it is free
    };
    struct Event {
        char name[12];
        int32_t value;
        int16_t onWait, onSignal;  // what these add
        uint16_t links, serial;
        bool used;
    };
    struct Pointer {
        int x, y, originX, originY;
        uint32_t buttons;
        uint16_t signal;  // to be sent once when it changes
        uint16_t owner;
    };

    void reset();
    Error dispatch(uint16_t code);
    void finish(Error);
    void describe(uint16_t code);
    void traceCall(uint16_t code);
    void note(const char* line);
    uint32_t signature(uint16_t code) const;
    Status step(int32_t& instructions);
    void lineReached();
    void stop(const char* what);
    // Nothing is fine at any address.
    bool range(uint32_t at, uint32_t size) const { return !size || (at - Guest::low <= Guest::size && Guest::size - (at - Guest::low) >= size); }

    // memory.cpp
    void resetMemory();
    // The colors of memory, VIDEO1 and VIDEO2 in the OS-9 manual. Its SYSRAM, 1, is taken as any.
    static constexpr uint32_t c_bankA = 0x80, c_bankB = 0x81;
    static bool knownColor(uint32_t color) { return color <= 1 || color == c_bankA || color == c_bankB; }
    uint32_t allocate(uint32_t size, uint16_t owner, uint32_t color = 0);
    uint32_t allocateIn(uint32_t size, uint16_t owner, bool bank);
    uint32_t allocate(uint32_t size) { return allocate(size, m_self.id); }
    void releaseAll(uint16_t owner);
    uint32_t largest(uint32_t color = 0) const;
    void trim(uint32_t at, uint32_t size);
    bool release(uint32_t at);
    uint32_t extend(uint32_t at, uint32_t size);

    // files.cpp
    void resetPaths();
    Path* path();
    void close(uint8_t open);
    int openPath(uint8_t open);
    Error callPath(uint16_t code);
    Error open(bool create);
    Error remove();
    Error read(bool line);
    Error write(bool line);
    Error seek();
    Error getStat();
    Error setStat();
    int findFile(const char* name) const;
    bool grow(File& file, uint32_t size);
    uint32_t nvrFree() const;
    uint8_t nvrRecord(uint32_t position) const;
    Error fileDescriptor(unsigned file);
    bool pathName(uint32_t at, char* out, unsigned size, uint32_t* end) const;

    // disc.cpp
    enum class Mount : uint8_t { None, Look, LookBehind, Search, Label, Table, Done };
    static constexpr Error c_again = 0xffff;  // the call has to be made again in the next field
    static constexpr uint32_t c_subheader = 4, c_data = 12;
    const uint8_t* sector(uint32_t block, bool slow = false);
    void pass();
    Error notYet();
    Error mount();
    void noteStart(const uint8_t* data);
    Error boot();
    const uint8_t* directory(unsigned number) const;
    Error find(const char* name, unsigned from, Path& path, unsigned& number);
    Error openDisc(const char* name, uint8_t mode, Path& path);
    Error changeDirectory();
    bool onDisc(const char* name) const;
    Error readDisc(Path& path, uint32_t to, uint32_t count, bool line);
    void copy(uint32_t to, const uint8_t* from, uint32_t size);

    // process.cpp
    static Error check(uint32_t at, uint32_t room);
    Error addModules(uint32_t at, uint32_t size);
    uint32_t findModule(const char* name, uint32_t type = 0) const;
    void hide(uint32_t module);
    bool news(const ModuleFile&) const;
    ModuleFile* fileOf(uint32_t module);
    void unlink(uint32_t module);
    bool runs(const ModuleFile&);
    bool constant(uint32_t at) const;
    Error unload();
    Error tooLarge(const char* what, uint32_t size);
    Error readModules(uint32_t& size);
    Error loadFile(const char* name, unsigned from, uint32_t color = 0);
    static Error initialize(uint32_t module, uint32_t base, uint32_t total);
    Error start(Process&, uint32_t module, uint32_t extra, uint32_t parameters, uint32_t color = 0);
    bool takeParameters();
    Error program(uint32_t& module, uint32_t& end);
    Error fork();
    Error wait();
    Error chain();
    Error link(bool load);
    void clear(Process&);
    void exit(uint16_t status);
    Process* process(uint32_t id);
    bool several() const;
    bool ready(const Process&);
    bool eventCame(const Process&);
    bool anyReady();
    void enqueue(Process&);
    bool schedule();
    void switchTo(Process&);

    // blackbox.cpp
    static constexpr uint16_t c_event = 0x2000;  // the codes of what is no call: signal, play, its end, a missed field
    struct Record {
        uint32_t time, last, d0, d1, d2, more;  // the first and the last time, and registers
        uint16_t code, count, error, process;
    };
    static constexpr unsigned c_records = 112;
    Record m_box[c_records] = {}, *m_recording = m_box;
    unsigned m_recorded = 0, m_named = 0;
    char m_names[6][32] = {};  // of the files that were opened last
    void record(uint16_t code, uint32_t d0, uint32_t d1 = 0, uint32_t d2 = 0, uint32_t more = 0);

    // globals.cpp
    void resetGlobals();
    void tickGlobals();
    void listModules();
    void describeProcess();
    Error systemVariable();
    Error copySystem(uint16_t code);

    // traps.cpp
    Error linkTrap();
    void unlinkTrap(Trap&);
    void unlinkTraps(Process&);
    bool push(uint32_t code, uint32_t pc);
    void trapped();
    void stopTrap(uint32_t function);

    // math.cpp
    bool math(uint32_t function);
    Error number(bool sign, bool point, struct Number&, uint32_t end = 0xffffffff);

    // library.cpp
    static constexpr uint16_t c_libraryCall = 0x1000;  // in Process::call, with the function
    struct Printer;
    uint32_t libraryData();
    Error library(uint32_t function);
    Error libraryCall(uint32_t function, uint32_t& result);
    void describeLibrary(uint32_t function);
    static void libraryName(uint32_t function, char* out);
    uint32_t argument(unsigned n);
    Error request(uint16_t code, uint32_t d0, uint32_t d1, uint32_t a0 = 0, uint32_t d2 = 0);
    uint32_t longAt(uint32_t at) const;     // zero where there is no memory
    uint8_t character(uint32_t at) const;  // too
    void setErrno(uint16_t e);
    uint32_t obtain(uint32_t size);
    void putBack(uint32_t at, uint32_t size, bool toSystem);
    uint32_t resizeMemory(uint32_t at, uint32_t from, uint32_t to);
    uint32_t block(uint32_t size);
    uint32_t memoryOf(uint32_t at);
    bool isStream(uint32_t f) const;
    uint32_t streamPath(uint32_t f, uint32_t standard) const;
    void streamFlag(uint32_t f, uint16_t flag);
    uint32_t streamDrop(uint32_t f);
    Error streamFill(uint32_t f);
    Error streamRead(uint32_t f, uint32_t to, uint32_t count, bool line);
    Error streamWrite(uint32_t f, uint32_t from, uint32_t count);
    Error seekPath(uint32_t path, uint32_t offset, uint32_t from);
    Error openStream(uint32_t name, uint32_t action, uint16_t& flags);
    Error appendFile(uint32_t name, uint32_t mode);
    Error makeFile(uint32_t name, uint32_t mode, uint32_t attributes);
    Error closeStream(uint32_t f);
    void print(Printer& out, uint32_t control, unsigned next);
    int scan(uint32_t& at, uint32_t end, uint32_t control, unsigned next);
    uint32_t brokenTime(int32_t t, uint32_t to);
    int32_t calendarTime(uint32_t from);
    uint32_t dateText(uint32_t from);

    // services.cpp
    static uint32_t moduleCrc(uint32_t at, uint32_t size, uint32_t crc);
    static void sealModule(uint32_t at, uint32_t size);
    Error time();
    Error date(bool toJulian);
    uint32_t today(uint32_t& inDay) const;
    Error setTime();
    Error bitMap(uint16_t code);
    Error parseName();
    Error compareNames();
    Error crc(bool module);
    Error dataModule();
    Error freeMemory();
    Error resize();
    Error copyMemory();
    Error alarm();
    void ring();

    // events.cpp
    Event* eventOf(uint32_t id);
    Error event();
    bool waited();
    bool wakeable() const;
    void wakeFor(Event&, bool all);

    // play.cpp
    Error startPlay(Path& path);
    bool play();
    bool hold(const uint8_t*);
    bool heard(uint32_t channel, uint32_t submode) const;
    uint32_t bufferFor(uint32_t channel, uint32_t submode) const;
    void playSector(const uint8_t* s);
    bool store(const uint8_t* s, uint32_t channel, uint32_t submode);
    void endPlay(Error, uint32_t submode = 0, const char* why = nullptr);

    // sound.cpp
    void resetSound();
    Map* map(uint32_t id);
    Error createMap();
    Error outputMap();
    Error mixMaps(bool stereo);
    void playMap();
    void endOutput();
    void cutOutput();
    bool mapHeard() const;
    Error setSound(bool data);
    Error getSound();

    // video.cpp
    void resetVideo();
    Table* table(uint32_t id, bool lines);
    uint32_t cell(const Table&, uint32_t line, uint32_t column) const;
    Error createTable(bool lines);
    Error displayControl();
    Error cursorControl();
    Error pointer(Path&, bool set);
    void stopAt(const char* group, uint32_t function);
    // For what can be left out: says so once for each, and the program goes on.
    Error without(const char* name, uint32_t function = 0xffff);

    Error sleep();
    Error begin(uint32_t module, const char* parameters);

    // Signals. They wait in a queue until the program may take them: between two of
    // its instructions, but not in the middle of a system call.
    static constexpr Error c_restored = 0xfffe;  // the registers are right already
    static constexpr Error c_carry = 0xfffd;     // an error without a number, by the carry alone
    void send(uint16_t signal, uint16_t process);
    static bool signaled(const Process& p) { return p.killed || p.awake || (p.signals && !p.masked); }
    bool signaled() const { return signaled(m_self); }
    void intercept();
    Error returnFromIntercept();

    Platform& m_platform;
    m68k::State& m_cpu;
    uint32_t m_before[16];  // d0 to d7 and a0 to a7 at a call, for the trace
    void describeResult(uint16_t error);
    // For the trace: a call that looks like one of the last ones is only counted, or a program that
    // looks at its controller all the time would do little else than print that.
    struct Seen {
        uint32_t call, result, used;
    } m_seen[12] = {}, *m_same = nullptr;
    uint32_t m_seenCount = 0, m_hidden = 0;
    bool m_quiet = false;
    uint16_t m_told = 0;  // the line signal, when it was printed
    uint32_t m_lowReads = 0, m_mathNotes = 0, m_calls = 0, m_instructions = 0, m_exitCode = 0;
    uint16_t m_lineSignal = 0, m_lineCount = 0, m_lineOwner = 0;
    bool m_shown = false, m_trace = false, m_stopped = false, m_exited = false;
    int m_lines = 240;

    static constexpr unsigned c_blocks = 128, c_files = 16, c_open = 48, c_modules = 32, c_tables = 32, c_pointers = 2, c_maps = 32, c_alarms = 16, c_events = 16;
    static constexpr uint32_t c_lineEvent = 0x10001;
    Block m_blocks[c_blocks];
    uint32_t m_border = 0;  // where bank B begins
    unsigned m_blockCount = 0;
    static constexpr uint32_t c_nvrSize = 8192;
    File m_files[c_files];
    uint8_t m_nvr[c_nvrSize];  // one file behind the other
    Path m_open[c_open];
    ModuleFile m_modules[c_modules];
    Process m_self = {};  // the one that runs, or the last one that did
    Process m_others[c_others];
    uint16_t m_reader = 0;  // the process that is in the middle of a call for the disc
    uint32_t m_slice = 0;   // when the one that runs began
    uint16_t m_nextId = 0;
    uint32_t m_loaded = 0, m_room = 0;  // where a file is being loaded to, and how much fits there
    uint8_t m_parameters[1024];
    Table m_tables[c_tables];
    Pointer m_pointers[c_pointers];
    struct {
        bool on;
        uint16_t owner, blink;
        int16_t x, y, hitX, hitY, originX, originY;  // the way programs count, twice the pixels
        uint32_t fields;                             // since the blinking began
        Display::Cursor shape;
    } m_cursor = {};
    void showCursor(Display::Sink&);
    Map m_maps[c_maps];
    Output m_output = {};
    Alarm m_alarms[c_alarms];
    uint32_t m_alarmId = 0;
    Event m_events[c_events];
    Display m_display;
    struct {
        const char* name;
        uint32_t function;
    } m_without[24] = {};

    Mount m_mount = Mount::None;
    bool m_streaming = false, m_slow = false;
    Play m_play = {};
    uint32_t m_holds = 0, m_heldTime = 0;
    uint32_t m_boxes = 0, m_failedPlays = 0;
    uint32_t m_progress = 0;  // how far it is
    uint32_t m_work = 0;      // the same for a function of the C library, which may need several calls
    uint32_t m_library = 0, m_arguments = 0;  // of that function: the data of the module, and the third argument
    struct {
        uint32_t d0, d1, d2;
    } m_answer = {};
    uint32_t m_globals = 0, m_descriptor = 0, m_processes = 0, m_directory = 0, m_residents = 0;  // see globals.cpp
    uint32_t m_tick = 0;  // that these have
    uint32_t m_firstDay = 0, m_firstTime = 0;  // the date and the hundredths of a second in it at the start
    uint32_t m_track = 0;     // where the CD-i track starts, all other numbers count from there
    uint32_t m_size = 0;      // of the track, in sectors
    uint32_t m_block = 0;     // the sector that the drive has next
    uint32_t m_table = 0, m_tableSize = 0, m_cached = 0, m_searched = 0;
    Path m_boot = {};
    const char* m_program = nullptr;
    char m_volume[33] = {}, m_application[129] = {};
    uint8_t m_records[2048];      // the last sector of a directory
    uint8_t m_directories[8192];  // the path table
};

}  // namespace cdi
