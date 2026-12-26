/*
 * MORSE KOCH 1.0 | Offline CW copy trainer for the Baofeng UV-5R Mini.
 * Open UV-5R Mini: https://github.com/MegaTheLEGEND/Open-UV5R-Mini
 * Catalog metadata and minimum system version are in manifest.json.
 * Lesson orders and drill reference: https://morsecodemaster.com/en/lessons/koch/
 * All audio is local. No RF, remote-control, channel or raw flash operations.
 */
#include "app/userapp.h"
#include "ui/font.h"
#include "platform/jl_sdk/fmrx.h"

#define RECORD 0x4B4F4302u
#define HISTORY 10
#define INK    RGB565(232,242,250)
#define TEAL   RGB565(78,232,193)
#define SKY    RGB565(117,192,255)
#define MUTED  RGB565(159,180,202)
#define PANEL  RGB565(19,34,49)
#define ROSE   RGB565(255,136,117)
#define GOLD   RGB565(255,211,103)

static const char orders[2][42] = {
    "KMRSUAPTLOWI.NJEF0Y,VG/Q9ZH38B?427C1D6X5",
    "KMURESNAPTLWI.JZ=FOY,VG5/Q92H38B?47C1D60X"
};
/* Same positions as the printed phone keypad. Inactive slots stay empty. */
static const char groups[10][7] = {
    "0", "1.,?/=", "ABC2", "DEF3", "GHI4", "JKL5", "MNO6", "PQRS7", "TUV8", "WXYZ9"
};

/* Plain text, with one optional word gap. Each exercise has 2..5
   copy positions. Words are sent as individual characters, not prosigns. */
static const char calls[][7] = {
    "VVV DE","QSO","QSL","CQ CQ","CQ DE","CQ DX","DE","QRZ","QTH","QRM",
    "QRN","QRP","QRO","QRS","QRQ","QRT","QSB","QSY","QRL","QSP",
    "QTC","QSK","RST","599","5NN","PSE","AGN","RPT","TNX","TU",
    "73","88","OM","DX","HW","BK","GM","GE","TU 73","TNX 73"
};
#define N_CALLS (sizeof calls / sizeof calls[0])
#define FORMAT_12 12u
static const char *code_for(char c)
{
    static const char letters[26][5] = {
        ".-", "-...", "-.-.", "-..", ".", "..-.", "--.", "....", "..",
        ".---", "-.-", ".-..", "--", "-.", "---", ".--.", "--.-", ".-.",
        "...", "-", "..-", "...-", ".--", "-..-", "-.--", "--.."
    };
    static const char numbers[10][6] = {
        "-----", ".----", "..---", "...--", "....-", ".....", "-....", "--...", "---..", "----."
    };
    if (c >= 'A' && c <= 'Z') return letters[c-'A'];
    if (c >= '0' && c <= '9') return numbers[c-'0'];
    switch (c) {
    case '.': return ".-.-.-";
    case ',': return "--..--";
    case '?': return "..--..";
    case '/': return "-..-.";
    case '=': return "-...-";
    default:  return "";
    }
}

/* The main score is earned only by checked answers to uniformly random
   symbols. Review and self-assessment have independent counters. Per-symbol
   counts include all modes, and are kept in lesson order. */
enum Feedback { MISTAKES, ALWAYS, HIDDEN };
enum Mode { CHECKED, CW_TEXT, FIVE, FOCUS };
typedef struct {
    uint8_t course, stage, wpm, autoplay;
    uint16_t hz, pause;
    uint8_t lang, feedback, format; /* Earlier test builds used this byte for hold time. */
    uint8_t recall, space; /* last two in tenths of a second */
} Config;
typedef struct {
    uint16_t total, good, misses[41], heard[41];
    uint16_t extra[3], right[3];
    uint8_t count, sent[HISTORY];
    char guess[HISTORY];
} Stats;
typedef struct { Config cfg; Stats score; } Record;
_Static_assert(sizeof(Record) <= 256, "app storage v1");

enum Page { HOME, LEVEL, SETUP, BOOK, LOG, ASK, RESULT, RESET, UNSAVED,
            LANG, RANK, SELF, CHECK, PREVIOUS, WAITING };
static struct {
    Record data;
    Config draft;
    const StorageFeature_t *store;
    const InputFeature_t *keys;
    enum Page page;
    enum Mode mode;
    uint8_t field, pos, target, group, ranked[41], weak;
    char batch[5];
    uint8_t count, word_at, marks, pending, last_id, last_call;
    char last_answer;
    bool have_last;
    bool repaint, changed, auto_next, offer, prompt, redraw_grid, next_only;
    uint32_t next_ms, session_ms, last_tick, save_ms;
} ui;
#define cfg_now (ui.data.cfg)
#define stats   (ui.data.score)

static bool due(uint32_t t) { return (int32_t)(gAppsUptimeMs - t) >= 0; }
static int limit(void) { return 40 + cfg_now.course; }
static const char *course(int i) { return i ? "LCWO" : "ARRL"; }
static char symbol(int i) { return orders[cfg_now.course][i]; }
static int lookup(char c)
{
    for (int i = 0; i < cfg_now.stage; ++i)
        if (symbol(i) == c) return i;
    return -1;
}
static int percent(void) { return stats.total ? 100u * stats.good / stats.total : 0; }
static bool passed(void) { return stats.total >= 10 && stats.good * 10u >= stats.total * 9u; }
static int clamp(int x, int lo, int hi) { return x < lo ? lo : x > hi ? hi : x; }
static int cycle(int x, int n) { return x < 0 ? n-1 : x >= n ? 0 : x; }

static bool valid(void)
{
    if (cfg_now.course > 1 || cfg_now.stage < 2 || cfg_now.stage > limit() ||
        cfg_now.wpm < 12 || cfg_now.wpm > 35 || cfg_now.hz < 400 || cfg_now.hz > 900 ||
        cfg_now.autoplay > 1 || cfg_now.pause < 200 || cfg_now.pause > 4000 ||
        (cfg_now.format > 10 && cfg_now.format!=FORMAT_12) || cfg_now.lang >= 8 ||
        cfg_now.feedback > HIDDEN || cfg_now.recall < 3 || cfg_now.recall > 40 ||
        cfg_now.space > 20 || stats.good > stats.total || stats.count > HISTORY || stats.count > stats.total) return false;
    for (int i=0;i<41;++i) if (stats.misses[i] > stats.heard[i]) return false;
    for (int i=0;i<3;++i) if (stats.right[i] > stats.extra[i]) return false;
    for (int i = 0; i < stats.count; ++i)
        if (stats.sent[i] >= cfg_now.stage || (stats.guess[i] && lookup(stats.guess[i])<0)) return false;
    return true;
}

static void changed(void)
{
    /* Do not erase a sector for every answer. A checkpoint after two minutes,
       or a final save on exit, is enough for normal sessions. */
    if (!ui.changed) ui.save_ms = gAppsUptimeMs + 120000u;
    ui.changed = true;
}

static bool save(void)
{
    if (!ui.changed || !ui.store) return true;
    if (ui.store->save(RECORD, &ui.data, sizeof ui.data) != sizeof ui.data) return false;
    ui.changed = false;
    return true;
}

static void clear_score(void)
{
    memset(&stats, 0, sizeof stats);
    ui.session_ms = 0;
    ui.offer = false;
    changed();
}

/* Non-blocking 8 kHz generator. Counting samples, not ticks, keeps element
   lengths stable at 35 WPM. A 4 ms ramp on both ends softens the clicks.
   The firmware drains a 512-sample queue. Never generate more than its room. */
enum AudioState { IDLE, LEAD, STREAM, TAIL, BEEP };
static struct {
    enum AudioState state;
    const char *next;
    char text[36];   /* five signs of up to six elements, four gaps and NUL */
    uint32_t at, timeout;
    uint16_t hz, unit, pos, length, phase;
    bool mark;
} snd;

static void stop_sound(void)
{
    if (snd.state == STREAM || snd.state == TAIL) FMRX_PcmStop();
    snd.state = IDLE;
}
static void play(char c, const Config *v)
{
    stop_sound();
    snd.next = code_for(c);
    snd.state = LEAD;
    snd.at = gAppsUptimeMs + 80u;      /* let any firmware key chirp finish */
    snd.hz = v->hz;
    snd.unit = (9600u + v->wpm / 2u) / v->wpm;
    snd.pos = snd.length = 0;
    snd.mark = false;
}

static void play_batch(void)
{
    play(ui.batch[0], &cfg_now);
    char *p = snd.text;
    for (int i=0; i<ui.count; ++i) {
        if (i) *p++ = i==ui.word_at ? '|' : ' ';
        p = Put(p,code_for(ui.batch[i]));
    }
    snd.next = snd.text;
}
static bool segment(void)
{
    if (!*snd.next) return false;
    snd.mark = !snd.mark;
    snd.pos = snd.phase = 0;
    snd.length = snd.unit;
    if (snd.mark) {
        if (*snd.next++ == '-') snd.length *= 3;
    } else if (*snd.next == ' ' || *snd.next == '|') {
        snd.length = (*snd.next++=='|' ? 7u : 3u)*snd.unit + 800u*cfg_now.space;
    }
    return true;
}

static int16_t sample(void)
{
    /* One cycle in 8000 phase steps, integer Hz. */
    static const int16_t wave[64] = {
        0,784,1561,2322,3061,3771,4445,5075,5657,6184,6652,7055,7391,7656,7846,7961,
        8000,7961,7846,7656,7391,7055,6652,6184,5657,5075,4445,3771,3061,2322,1561,784,
        0,-784,-1561,-2322,-3061,-3771,-4445,-5075,-5657,-6184,-6652,-7055,-7391,-7656,-7846,-7961,
        -8000,-7961,-7846,-7656,-7391,-7055,-6652,-6184,-5657,-5075,-4445,-3771,-3061,-2322,-1561,-784
    };
    int x = snd.pos++;
    if (!snd.mark) return 0;
    int ramp = snd.length - 1 - x;
    if (ramp > x) ramp = x;
    int s = wave[snd.phase / 125u];
    snd.phase += snd.hz;
    if (snd.phase >= 8000) snd.phase -= 8000;
    return (int16_t)(ramp < 32 ? s * ramp / 32 : s);
}

static void pump(void)
{
    if (snd.state == IDLE) return;
    if (snd.state == LEAD) {
        if (!due(snd.at)) return;
        snd.state = FMRX_PcmStart() ? STREAM : BEEP;
        snd.timeout = gAppsUptimeMs + 22000u;
    }
    if (due(snd.timeout)) { stop_sound(); return; }
    if (snd.state == BEEP) {           /* systems without the PCM output */
        if (!due(snd.at)) return;
        if (!segment()) { stop_sound(); return; }
        uint16_t ms = (snd.length + 4u) / 8u;
        if (snd.mark) RADIO_Beep(snd.hz, ms);
        snd.at += ms;
        return;
    }
    if (snd.state == TAIL) {
        if (due(snd.at)) stop_sound();
        return;
    }
    int room = 512 - (int)FMRX_PcmQueued();
    while (room > 0) {
        int16_t b[64];
        unsigned n = 0;
        while (n < 64u && n < (unsigned)room) {
            if (snd.pos == snd.length && !segment()) break;
            b[n++] = sample();
        }
        if (!n) {
            if (!FMRX_PcmQueued()) {
                snd.state = TAIL;
                snd.at = gAppsUptimeMs + 30u;  /* let the DAC itself drain */
            }
            break;
        }
        if (FMRX_PcmPut(b, n) != n) { stop_sound(); break; }
        room -= (int)n;
    }
}



static void go(enum Page p)
{
    stop_sound();
    ui.auto_next = ui.prompt = ui.next_only = ui.redraw_grid = false;
    ui.pending = 0;
    ui.page = p;
    ui.repaint = true;
}

/* Rank once on entering the list, so practice does not move its own keys.
   More misses first, then fewer exposures, then course order. */
static void rank_list(void)
{
    ui.weak = ui.pos = 0;
    for (int i=0; i<cfg_now.stage; ++i) {
        if (stats.misses[i] && ui.weak < 5) ++ui.weak;
        int j = i;
        while (j) {
            int k = ui.ranked[j-1];
            if (stats.misses[k] > stats.misses[i] ||
                (stats.misses[k] == stats.misses[i] && stats.heard[k] <= stats.heard[i])) break;
            ui.ranked[j--] = (uint8_t)k;
        }
        ui.ranked[j] = (uint8_t)i;
    }
    go(RANK);
}
static void exposure(int i, bool ok)
{
    if (stats.heard[i] == 65535u) {
        stats.heard[i] /= 2;
        stats.misses[i] /= 2;
    }
    ++stats.heard[i];
    if (!ok) ++stats.misses[i];
    changed();
}
static void practice_mark(int i, bool ok)
{
    int m = ui.mode-1;
    if (stats.extra[m] == 65535u) {
        stats.extra[m] /= 2;
        stats.right[m] /= 2;
    }
    ++stats.extra[m];
    if (ok) ++stats.right[m];
    if (i>=0) exposure(i,ok); /* CW text may include a sign outside this stage. */
    else changed();
}
static void self_play(void)
{
    go(SELF);
    play_batch();
}
static void ask(void)
{
    if (ui.mode == CW_TEXT || ui.mode == FIVE) {
        ui.marks = ui.word_at = 0;
        if (ui.mode==FIVE) {
            ui.count=5;
            for (int i=0; i<5; ++i) ui.batch[i]=symbol(Random(cfg_now.stage));
        } else {
            /* The full bank is available even at stage 2. Skip the last
               item when drawing again. Replays don't change the draw. */
            unsigned n=Random(N_CALLS-(ui.last_call!=0));
            if (ui.last_call && n+1>=ui.last_call) ++n;
            ui.last_call=n+1;
            ui.count=0;
            for (const char *p=calls[n]; *p; ++p) {
                if (*p==' ') ui.word_at=ui.count;
                else if (ui.count<5) ui.batch[ui.count++]=*p;
            }
        }
        self_play();
        return;
    }
    bool fast = ui.page == ASK;
    bool grouped = ui.group != 0;
    go(ASK);
    ui.group = 0;
    ui.target = ui.mode == FOCUS && ui.weak && Random(2)
                ? ui.ranked[Random(ui.weak)] : Random(cfg_now.stage);
    ui.next_only = fast;
    ui.redraw_grid = grouped;
    play(symbol(ui.target), &cfg_now);
}
static void start_mode(enum Mode m)
{
    ui.mode = m;
    ui.have_last = false;
    ui.offer = false;
    ask();
}
static void level(int dir)
{
    go(LEVEL);
    ui.pos = (uint8_t)clamp(cfg_now.stage + dir,2,limit());
}
static void answer(char c)
{
    bool ok = c == symbol(ui.target), was = passed();
    ui.last_id = ui.target;
    ui.last_answer = c;
    ui.have_last = true;
    if (ui.mode == CHECKED) {
        if (stats.total == 65535u) { stats.total /= 2; stats.good /= 2; }
        ++stats.total;
        if (ok) ++stats.good;
        if (stats.count < HISTORY) ++stats.count;
        for (int i = stats.count-1; i>0; --i) {
            stats.sent[i] = stats.sent[i-1];
            stats.guess[i] = stats.guess[i-1];
        }
        stats.sent[0] = ui.target;
        stats.guess[0] = c;
        exposure(ui.target,ok);
    } else practice_mark(ui.target,ok);
    ui.offer = passed() && !was;
    bool show = cfg_now.feedback == ALWAYS || (!ok && cfg_now.feedback == MISTAKES);
    if (!show && !ui.offer) {
        if (cfg_now.autoplay) ask();
        else go(WAITING);
        return;
    }
    go(RESULT);
    ui.auto_next = cfg_now.autoplay && !ui.offer;
    ui.next_ms = gAppsUptimeMs + cfg_now.pause;
}

static bool group_enabled(int g)
{
    for (const char *p=groups[g]; *p; ++p)
        if (lookup(*p)>=0) return true;
    return false;
}

/* Group selection is navigation. Only a valid sign or an explicit skip
   changes the score. Queue early answers while the tone drains. */
static void select_answer(KEY_Code_t k, int d)
{
    if (ui.pending) return;
    char c=0;
    if (k!=KEY_EQUALS) {
        if (d<0) return;
        if (cfg_now.stage<=10) {
            int i=d ? d-1 : 9;
            if (i>=cfg_now.stage) return;
            c=symbol(i);
        } else if (!d) c='0';
        else if (!ui.group) {
            if (group_enabled(d)) { ui.group=d; ui.redraw_grid=true; }
            return;
        } else {
            if (d>6) return;
            c=groups[ui.group][d-1];
        }
        if (!c || lookup(c)<0) return;
    }
    if (snd.state==IDLE) answer(c);
    else if (snd.state!=LEAD) ui.pending=c ? (uint8_t)c : 255;
}
static void adjust(int dir)
{
    Config *v = &ui.draft;
    switch (ui.field) {
    case 1: v->wpm = clamp(v->wpm+dir,12,35); break;
    case 2: v->hz = clamp(v->hz+dir*10,400,900); break;
    case 3: v->feedback = cycle(v->feedback+dir,3); break;
    case 4: v->pause = clamp(v->pause+dir*100,200,4000); break;
    case 5: v->course ^= 1; break;
    case 6: v->autoplay ^= 1; break;
    case 7: v->recall = clamp(v->recall+dir,3,40); break;
    case 8: v->space = clamp(v->space+dir,0,20); break;
    }
}
static void resume_ask(void)
{
    go(ASK);
    ui.group = 0;
    play(symbol(ui.target), &cfg_now);
}
static AppsResult_t key(KEY_Code_t k)
{
    int d = KEY_Digit(k);
    int dir = k==KEY_ACT_UP ? 1 : k==KEY_ACT_DOWN ? -1 : 0;
    bool menu = k==KEY_ACT_MENU, star = k==KEY_STAR;
    if (k==KEY_ACT_EXIT) {
        if (ui.page==HOME) {
            if (save()) return APPS_EXIT;
            go(UNSAVED);
        } else if (ui.page==UNSAVED) return APPS_EXIT;
        else if (ui.page==PREVIOUS) resume_ask();
        else if (ui.page==ASK && ui.group) { ui.group=0; ui.pending=0; ui.redraw_grid=true; }
        else if (ui.mode==FOCUS && (ui.page==ASK || ui.page==RESULT || ui.page==WAITING))
            rank_list();
        else go(HOME);
        return APPS_STAY;
    }
    switch (ui.page) {
    case HOME:
        if (menu) start_mode(CHECKED);
        else if (dir) level(dir);
        else if (d==1) { ui.draft=cfg_now; ui.field=1; go(SETUP); }
        else if (d==2) { ui.pos=cfg_now.stage-1; go(BOOK); }
        else if (d==3) { ui.pos=0; go(LOG); }
        else if (d==4) rank_list();
        else if (d==5 || d==6) start_mode(d==5 ? CW_TEXT : FIVE);
        else if (d==9) { ui.pos=cfg_now.lang; go(LANG); }
        else if (d==0) go(RESET);
        else if (star) play(symbol(cfg_now.stage-1),&cfg_now);
        break;
    case LANG:
        if (d>=1 && d<=8) ui.pos=d-1;
        if (dir) ui.pos=cycle(ui.pos-dir,8);
        if (menu || (d>=1 && d<=8)) { cfg_now.lang=ui.pos; changed(); go(HOME); }
        ui.repaint=true;
        break;
    case LEVEL:
        if (dir) {
            stop_sound();
            ui.pos=clamp(ui.pos+dir,2,limit());
            ui.repaint=true;
        } else if (star) play(symbol(ui.pos-1),&cfg_now);
        else if (menu) {
            if (ui.pos!=cfg_now.stage) { cfg_now.stage=ui.pos; clear_score(); }
            go(HOME);
        }
        break;
    case SETUP:
        stop_sound();
        if (d>=1 && d<=8) ui.field=d;
        else if (dir) adjust(dir);
        else if (star) play('K',&ui.draft);
        else if (menu) {
            if (ui.draft.course!=cfg_now.course) { ui.draft.stage=2; clear_score(); }
            cfg_now=ui.draft;
            changed();
            go(HOME);
        }
        ui.repaint=true;
        break;
    case RANK:
    case BOOK:
    case LOG: {
        int n = ui.page==RANK ? cfg_now.stage : ui.page==BOOK ? limit() : stats.count;
        if (!n) break;
        if (dir) {
            stop_sound();
            ui.pos=cycle(ui.pos+(ui.page==BOOK ? dir : -dir),n);
            ui.repaint=true;
        } else if (ui.page==RANK && menu) {
            if (ui.weak) start_mode(FOCUS);
        } else if (star || menu)
            play(symbol(ui.page==RANK ? ui.ranked[ui.pos] :
                        ui.page==BOOK ? ui.pos : stats.sent[ui.pos]),&cfg_now);
        break;
    }
    case ASK:
        if (menu && ui.have_last) go(PREVIOUS);
        else if (star || menu) {
            if (snd.state==IDLE) { play(symbol(ui.target),&cfg_now); ui.prompt=true; }
        } else select_answer(k,d);
        break;
    case PREVIOUS:
        if (menu) resume_ask();
        else if (star) play(symbol(ui.last_id),&cfg_now);
        break;
    case WAITING:
        if (menu) ask();
        else if (star) { go(RESULT); play(symbol(ui.last_id),&cfg_now); }
        break;
    case RESULT:
        if (star) {
            ui.auto_next=false;
            play(symbol(ui.last_id), &cfg_now);
            ui.repaint=true;
        } else if (menu) {
            if (ui.offer && cfg_now.stage<limit()) level(1);
            else ask();
        } else if (d==1 && ui.offer) ask();
        break;
    case SELF:
        if (snd.state==IDLE) {
            if (star) self_play();
            else if (menu) go(CHECK);
        }
        break;
    case CHECK:
        if (star) self_play();
        else if (d>=1 && d<=ui.count) {
            ui.marks ^= 1u<<(d-1);
            ui.repaint=true;
        } else if (menu) {
            for (int i=0;i<ui.count;++i) practice_mark(lookup(ui.batch[i]),!(ui.marks & (1u<<i)));
            ask();
        }
        break;
    case RESET:
        if (menu) { clear_score(); go(HOME); }
        break;
    case UNSAVED:
        if (menu && save()) return APPS_EXIT;
        if (d==1) go(HOME);
        break;
    }
    return APPS_STAY;
}


static const char lang_id[8][3] = { "EN","ES","DE","PL","CS","RU","IT","FR" };
/* Eight NUL-separated translations per label, in firmware language order.
   Store offsets instead of pointers so the loader needs no relocations here. */
#define LABELS(X) \
    X(T_START, "START\0INICIO\0START\0START\0START\0СТАРТ\0VIA\0DÉBUT") \
    X(T_STAGE, "STAGE\0NIVEL\0STUFE\0ETAP\0STUPEŇ\0ЭТАП\0FASE\0NIVEAU") \
    X(T_SET, "SETUP\0AJUSTES\0OPTIONEN\0OPCJE\0VOLBY\0НАСТР.\0OPZIONI\0RÉGLAGES") \
    X(T_LOGS, "LOG\0DIARIO\0VERLAUF\0DZIENNIK\0DENÍK\0ЖУРНАЛ\0DIARIO\0JOURNAL") \
    X(T_ERRORS, "ERRORS\0ERRORES\0FEHLER\0BŁĘDY\0CHYBY\0ОШИБКИ\0ERRORI\0ERREURS") \
    X(T_COPY, "COPY\0COPIA\0KOPIE\0ODBIÓR\0PŘÍJEM\0ПРИЕМ\0COPIA\0COPIE") \
    X(T_ZERO, "RESET\0BORRAR\0LÖSCHEN\0WYZERUJ\0SMAZAT\0СБРОС\0AZZERA\0EFFACER") \
    X(T_TONE, "TONE\0TONO\0TON\0TON\0TÓN\0ТОН\0TONO\0TON") \
    X(T_SHOW, "SHOW\0MOSTRAR\0ANZEIGE\0POKAŻ\0UKÁZAT\0ПОКАЗ\0MOSTRA\0AFFICHER") \
    X(T_PAUSE, "PAUSE\0PAUSA\0PAUSE\0PAUZA\0PAUZA\0ПАУЗА\0PAUSA\0PAUSE") \
    X(T_ORDER, "ORDER\0ORDEN\0FOLGE\0KOLEJNOŚĆ\0POŘADÍ\0КУРС\0ORDINE\0ORDRE") \
    X(T_REVEAL, "REVEAL\0RESPUESTA\0AUFLÖSUNG\0ODPOWIEDŹ\0ODPOVĚĎ\0ОТКРЫТЬ\0RISPOSTA\0RÉPONSE") \
    X(T_GAP, "EXTRA GAP\0PAUSA +\0ABSTAND +\0ODSTĘP +\0MEZERA +\0ИНТЕРВАЛ+\0SPAZIO +\0ESPACE +") \
    X(T_ALL, "ALL\0TODO\0ALLE\0WSZYSTKO\0VŠE\0ВСЕ\0TUTTO\0TOUT") \
    X(T_OFF, "OFF\0NO\0AUS\0WYŁ.\0VYP.\0ВЫКЛ\0NO\0NON") \
    X(T_HEAR, "LISTEN\0ESCUCHA\0HÖREN\0SŁUCHAJ\0POSLOUCHEJ\0СЛУШАЙТЕ\0ASCOLTA\0ÉCOUTEZ") \
    X(T_ANSWER, "ANSWER\0RESPUESTA\0ANTWORT\0ODPOWIEDŹ\0ODPOVĚĎ\0ОТВЕТ\0RISPOSTA\0RÉPONSE") \
    X(T_AGAIN, "PLAY\0OÍR\0TON\0GRAJ\0HRÁT\0ЗВУК\0SUONA\0SON") \
    X(T_SKIP, "SKIP\0SALTAR\0WEITER\0POMIŃ\0PŘESKOČ\0ПРОПУСК\0SALTA\0PASSER") \
    X(T_NEXT, "NEXT\0SIGUIENTE\0WEITER\0DALEJ\0DALŠÍ\0ДАЛЬШЕ\0AVANTI\0SUITE") \
    X(T_LAST, "LAST\0ANTERIOR\0ZULETZT\0OSTATNI\0MINULÝ\0ПРОШЛЫЙ\0ULTIMO\0AVANT") \
    X(T_WRONG, "WRONG\0ERROR\0FALSCH\0BŁĄD\0CHYBA\0ОШИБКА\0ERRORE\0FAUX") \
    X(T_PASS, "PASSED\0SUPERADO\0BESTANDEN\0ZALICZONE\0SPLNĚNO\0ПРОЙДЕНО\0SUPERATO\0RÉUSSI") \
    X(T_PRACTICE, "PRACTICE\0PRACTICAR\0ÜBEN\0ĆWICZ\0CVIČIT\0ПРАКТИКА\0ESERCIZI\0EXERCICE") \
    X(T_EMPTY, "NO DATA\0SIN DATOS\0KEINE DATEN\0BRAK DANYCH\0BEZ DAT\0НЕТ ДАННЫХ\0NESSUN DATO\0AUCUNE DONNÉE") \
    X(T_NOSAVE, "NOT SAVED\0SIN GUARDAR\0NICHT GESPEICHERT\0NIE ZAPISANO\0NEULOŽENO\0НЕ СОХРАНЕНО\0NON SALVATO\0NON ENREGISTRÉ") \
    X(T_MARK, "MARK YOUR MISTAKES\0MARCA TUS ERRORES\0MARKIERE DEINE FEHLER\0ZAZNACZ SWOJE BŁĘDY\0OZNAČ SVÉ CHYBY\0ОТМЕТЬТЕ СВОИ ОШИБКИ\0SEGNA I TUOI ERRORI\0NOTEZ VOS ERREURS") \
    X(T_SEEN, "TRIES\0INTENTOS\0VERSUCHE\0PRÓBY\0POKUSY\0ПОПЫТКИ\0PROVE\0ESSAIS") \
    X(T_GOAL, "GOAL\0META\0ZIEL\0CEL\0CÍL\0ЦЕЛЬ\0META\0BUT") \
    X(T_GROUP, "GROUP\0GRUPO\0GRUPPE\0GRUPA\0SKUPINA\0ГРУППА\0GRUPPO\0GROUPE") \
    X(T_WRITE, "WRITE ON PAPER\0ESCRIBE EN PAPEL\0AUFSCHREIBEN\0ZAPISZ NA KARTCE\0ZAPIŠ NA PAPÍR\0ЗАПИШИТЕ НА БУМАГЕ\0SCRIVI SU CARTA\0NOTEZ SUR PAPIER") \
    X(T_CORRECT, "CORRECT TEXT\0TEXTO CORRECTO\0RICHTIGER TEXT\0POPRAWNY TEKST\0SPRÁVNÝ TEXT\0ВЕРНЫЙ ТЕКСТ\0TESTO CORRETTO\0TEXTE CORRECT")

#define AS_KEY(id, text) id,
enum Word { LABELS(AS_KEY) };
#undef AS_KEY
#define AS_FIELD(id, text) char id[sizeof(text)];
struct LabelText { LABELS(AS_FIELD) };
#undef AS_FIELD

static const char *tr(enum Word w)
{
#define AS_TEXT(id, text) text,
    static const struct LabelText labels={ LABELS(AS_TEXT) };
#undef AS_TEXT
#define AS_OFFSET(id, text) offsetof(struct LabelText,id),
    static const uint16_t offset[]={ LABELS(AS_OFFSET) };
#undef AS_OFFSET
    const char *p=(const char *)&labels+offset[w];
    for (int i=0; i<cfg_now.lang; ++i) while (*p++) {}
    return p;
}
#undef LABELS

/* Self-contained 5x7 Russian capitals (five bits per row), including on
   systems predating Cyrillic support.
   The standard UI renders ASCII and the title bar on all versions. */
static const uint8_t ru[32][7] = {
    {14,17,17,31,17,17,17}, {31,16,16,30,17,17,30}, /* А Б */
    {30,17,17,30,17,17,30}, {31,16,16,16,16,16,16}, /* В Г */
    {6,10,10,10,10,31,17},  {31,16,16,30,16,16,31}, /* Д Е */
    {21,21,21,14,21,21,21}, {14,17,1,6,1,17,14},    /* Ж З */
    {17,17,19,21,25,17,17}, {10,4,17,19,21,25,17},  /* И Й */
    {17,18,20,24,20,18,17}, {15,9,9,9,9,9,17},      /* К Л */
    {17,27,21,21,17,17,17}, {17,17,17,31,17,17,17}, /* М Н */
    {14,17,17,17,17,17,14}, {31,17,17,17,17,17,17}, /* О П */
    {30,17,17,30,16,16,16}, {14,17,16,16,16,17,14}, /* Р С */
    {31,4,4,4,4,4,4},       {17,17,17,15,1,17,14},  /* Т У */
    {4,14,21,21,21,14,4},   {17,17,10,4,10,17,17},  /* Ф Х */
    {18,18,18,18,18,31,1},  {17,17,17,15,1,1,1},    /* Ц Ч */
    {21,21,21,21,21,21,31}, {21,21,21,21,21,31,1},  /* Ш Щ */
    {24,8,8,14,9,9,14},     {17,17,17,25,21,21,25}, /* Ъ Ы */
    {16,16,16,30,17,17,30}, {14,17,1,15,1,17,14},   /* Ь Э */
    {18,21,21,29,21,21,18}, {15,17,17,15,5,9,17}    /* Ю Я */
};
static int columns(const char *s)
{
    int n = 0;
    while (*s) if (((unsigned char)*s++ & 0xC0u) != 0x80u) ++n;
    return n;
}
static void text_at(int x, int y, const char *s, uint16_t color, uint16_t bg, int scale)
{
    while (*s && x + 6*scale <= 128) {
        unsigned char c = (unsigned char)*s++;
        if (c == 0xD0 && (unsigned char)*s >= 0x90 && (unsigned char)*s <= 0xAF) {
            const uint8_t *g = ru[(unsigned char)*s++ - 0x90];
            ST7735S_SetWindow(x,y,6*scale,8*scale);
            for (int j=0; j<8*scale; ++j) {
                unsigned bits = j < 7*scale ? g[j/scale] : 0;
                for (int i=0; i<6*scale; ++i)
                    ST7735S_PushPixel((bits & (16u >> (i/scale))) ? color : bg);
            }
            ST7735S_End();
        } else {
            char a[3] = {(char)c,0,0};
            if (c>=0xC2 && *s) {
                a[1] = *s++;
#ifndef FONT_CYR_FIRST
                /* Older systems: display accented labels in plain Latin. */
                const char *t = "ÁÉÍÓÚÝÖÜÑĄĆĘŁŃŚŹŻČĚŘŠŤŮŽŇĎÇ";
                const char *fold = "AEIOUYOUNACELNSZZCERSTUZNDC";
                int i = 0;
                while (t[0] && (t[0]!=a[0] || t[1]!=a[1])) { t+=2; ++i; }
                a[0] = t[0] ? fold[i] : '?';
                a[1] = 0;
#endif
            }
            UI_PrintString(a,x,y,color,bg,scale);
        }
        x += 6*scale;
    }
}
static void centered(int y, const char *s, uint16_t color, int scale)
{
    int x = 64 - columns(s) * 3 * scale;
    text_at(x < 0 ? 0 : x, y, s, color, COLOR_BG, scale);
}
static void line(int y, const char *s, uint16_t color) { centered(y, s, color, 1); }
static char *letter(char *p, char c) { *p++ = c; *p = 0; return p; }
static char *ratio(char *b, int a, int n) { return PutInt(letter(PutInt(b,a),'/'),n); }
static void bar(int y, int value, uint16_t color)
{
    ST7735S_FillRect(4, y, 120, 3, PANEL);
    if (value) ST7735S_FillRect(4, y, (uint8_t)(120*value/100), 3, color);
}
static void score_line(int y)
{
    char b[48];
    char *p = ratio(b, stats.good, stats.total);
    Put(PutInt(Put(p,"   "),percent()),"%");
    line(y,b, passed() ? TEAL : INK);
}
static void pattern(int y, char c)
{
    const char *s = code_for(c);
    int width = -4;
    for (const char *p = s; *p; ++p) width += *p == '-' ? 19 : 9;
    int x = (128 - width)/2;
    while (*s) {
        int w = *s++ == '-' ? 15 : 5;
        ST7735S_FillRect(x,y,w,5,TEAL);
        x += w+4;
    }
}
static void card(char c)
{
    char b[2] = {c,0};
    centered(29,b,INK,4);
    pattern(66,c);
}
static void elapsed(char *b)
{
    unsigned sec = ui.session_ms / 1000u;
    char *p = letter(PutInt(b,(int)(sec/60u)),':');
    if ((sec%60u) < 10) p = letter(p,'0');
    PutInt(p,(int)(sec%60u));
}


static void label(int x,int y,const char *prefix,const char *s,uint16_t ink)
{
    char b[48];
    Put(Put(b,prefix),s);
    text_at(x,y,b,ink,COLOR_BG,1);
}
static void home_screen(void)
{
    char b[48];
    Clear("MORSE KOCH",course(cfg_now.course));
    ratio(b,cfg_now.stage,limit());
    text_at(4,15,b,TEAL,COLOR_BG,2);
    letter(cfg_now.stage==2 ? letter(b,'K') : b,symbol(cfg_now.stage-1));
    text_at(124-12*columns(b),15,b,INK,COLOR_BG,2);
    Put(PutInt(Put(PutInt(b,cfg_now.wpm)," WPM    "),cfg_now.hz)," HZ");
    line(34,b,MUTED);
    if (stats.total) score_line(45);
    else { Put(Put(b,tr(T_GOAL)),"  90% / 10+"); line(45,b,GOLD); }
    /* Two-pixel spaces keep both shortcuts readable in all languages. */
    const char *start=tr(T_START), *stage=tr(T_STAGE);
    int x=127-6*columns(stage);
    ST7735S_FillRect(0,56,128,13,TEAL);
    text_at(1,59,"MENU",COLOR_BG,TEAL,1);
    text_at(27,59,start,COLOR_BG,TEAL,1);
    text_at(x-32,59,"UP/DN",COLOR_BG,TEAL,1);
    text_at(x,59,stage,COLOR_BG,TEAL,1);
    int divider=(27+6*columns(start)+x-32)/2-1;
    ST7735S_FillRect(divider,56,1,13,COLOR_BG);
    label(3,73,"1 ",tr(T_SET),INK);
    label(68,73,"2 ","ABC",INK);
    label(3,84,"3 ",tr(T_LOGS),INK);
    label(68,84,"4 ",tr(T_ERRORS),GOLD);
    Put(Put(b,tr(T_COPY))," CW");
    label(3,95,"5 ",b,SKY);
    Put(Put(b,tr(T_COPY))," 5");
    label(68,95,"6 ",b,SKY);
    label(3,106,"0 ",tr(T_ZERO),MUTED);
    label(68,106,"9 LANG ",lang_id[cfg_now.lang],MUTED);
    if (!ui.store || !ui.keys) line(118,!ui.store ? tr(T_NOSAVE) : "PTT ON",ROSE);
    else if (passed()) line(118,tr(T_PASS),TEAL);
    else line(118,"UP/DN   *   EXIT",MUTED);
}
static void setting_row(int i,const char *s,const char *value,bool selected)
{
    char b[5];
    int y=16+(i-1)*12;
    uint16_t bg=selected?TEAL:COLOR_BG, col=selected?COLOR_BG:INK;
    if (selected) ST7735S_FillRect(2,y-2,124,12,bg);
    PutInt(b,i);
    text_at(4,y,b,selected?col:SKY,bg,1);
    text_at(16,y,s,col,bg,1);
    text_at(124-6*columns(value),y,value,col,bg,1);
}
static void setup_screen(void)
{
    Config *v=&ui.draft;
    char b[24];
    Clear("MORSE KOCH","SET");
    for (int i=1;i<=8;++i) {
        const char *s="", *r=b;
        switch (i) {
        case 1: s="WPM"; PutInt(b,v->wpm); break;
        case 2: s=tr(T_TONE); Put(PutInt(b,v->hz)," HZ"); break;
        case 3: s=tr(T_SHOW); r=tr(v->feedback==MISTAKES?T_ERRORS:v->feedback==ALWAYS?T_ALL:T_OFF); break;
        case 4: s=tr(T_PAUSE); Put(PutInt(b,v->pause)," MS"); break;
        case 5: s=tr(T_ORDER); r=course(v->course); break;
        case 6: s="AUTO NEXT"; r=v->autoplay ? "ON" : "OFF"; break;
        case 7: s=tr(T_REVEAL); Put(PutInt(b,v->recall*100)," MS"); break;
        case 8: s=tr(T_GAP); Put(PutInt(b,v->space*100)," MS"); break;
        }
        setting_row(i,s,r,i==ui.field);
    }
    line(116,v->course!=cfg_now.course ? "MENU > 2 / RESET" : "1-8  UP/DN  *  MENU",GOLD);
}
static void study_screen(void)
{
    char b[48];
    bool book=ui.page==BOOK;
    int n=book ? ui.pos+1 : ui.pos;
    ratio(b,n,limit());
    Clear(book?"ABC":"KOCH",b);
    line(15,book ? course(cfg_now.course) : n==2 ? "K + M" : tr(T_STAGE),SKY);
    card(symbol(n-1));
    if (book) {
        line(77,tr(T_ERRORS),MUTED);
        ratio(b,stats.misses[n-1],stats.heard[n-1]);
        line(88,b,stats.misses[n-1]?ROSE:INK);
    } else {
        line(79,n==cfg_now.stage ? tr(T_STAGE) : tr(T_ZERO),GOLD);
        bar(92,100*n/limit(),TEAL);
    }
    line(103,"UP/DN   *",INK);
    line(116,book?"EXIT":"MENU OK    EXIT",MUTED);
}
static void table_screen(void)
{
    char b[48];
    bool rank=ui.page==RANK;
    int n=rank?cfg_now.stage:stats.count;
    ratio(b,n?ui.pos+1:0,n);
    Clear(rank?"STATS":"LOG",b);
    if (!n) { line(53,tr(T_EMPTY),MUTED); line(115,"EXIT",INK); return; }
    if (rank) {
        Put(Put(Put(b,tr(T_ERRORS))," / "),tr(T_SEEN));
        line(15,b,MUTED);
    } else line(15,"CW  >  ABC    .-",MUTED);
    int first=ui.pos/6*6;
    for (int j=0; j<6 && j+first<n; ++j) {
        int i=first+j, y=28+j*12;
        bool sel=i==ui.pos;
        uint16_t bg=sel?PANEL:COLOR_BG;
        if (sel) ST7735S_FillRect(1,y-2,126,11,bg);
        int k=rank ? ui.ranked[i] : stats.sent[i];
        char c=symbol(k);
        char *p=letter(letter(b,sel?'>':' '),c);
        if (rank) {
            unsigned bad=stats.misses[k], seen=stats.heard[k];
            text_at(2,y,b,sel?GOLD:INK,bg,1);
            ratio(b,bad,seen);
            text_at(22,y,b,bad?ROSE:MUTED,bg,1);
            if (seen) Put(PutInt(b,100u*bad/seen),"%");
            else Put(b,"-");
            text_at(125-6*columns(b),y,b,SKY,bg,1);
        } else {
            char a=stats.guess[i];
            Put(Put(letter(Put(p,"  >  "),a?a:'_'),"   "),code_for(c));
            text_at(4,y,b,c==a?TEAL:ROSE,bg,1);
        }
    }
    line(103,"UP/DN   *   EXIT",MUTED);
    if (rank && ui.weak) { Put(Put(b,"MENU "),tr(T_PRACTICE)); line(116,b,TEAL); }
    else if (rank) line(116,"0",TEAL);
}

/* One page per tap, using the same physical positions as the keypad. */
static void prompt_line(void)
{
    char b[20];
    ST7735S_FillRect(0,28,128,8,COLOR_BG);
    if (ui.group) {
        Put(Put(PutInt(b,ui.group),"  "),groups[ui.group]);
        line(28,b,TEAL);
    } else line(28,tr(snd.state!=IDLE?T_HEAR:cfg_now.stage>10?T_GROUP:T_ANSWER),TEAL);
}
static void grid(void)
{
    int n=cfg_now.stage;
    ST7735S_FillRect(0,39,128,63,COLOR_BG);
    bool bank=n>10 && !ui.group;
    int count=bank ? 9 : ui.group ? 6 : n;
    for (int i=0;i<count;++i) {
        char num[2]={(char)('0'+(i+1)%10),0};
        int x=2+42*(i%3);
        if (bank) {
            if (!group_enabled(i+1)) continue;
            int y=40+21*(i/3);
            const char *s=groups[i+1];
            ST7735S_FillRect(x,y,40,19,PANEL);
            text_at(x+17,y+1,num,SKY,PANEL,1);
            int left=x+20-3*columns(s);
            while (*s) {
                char ch[2]={*s++,0};
                text_at(left,y+10,ch,lookup(ch[0])<0?RGB565(87,105,117):INK,PANEL,1);
                left+=6;
            }
        } else {
            char ch[2]={ui.group ? groups[ui.group][i] : symbol(i),0};
            if (!ch[0] || lookup(ch[0])<0) continue;
            if (count<=3) {
                int w=count==2?60:40;
                x=(128-(w+2)*count)/2+1+i*(w+2);
                ST7735S_FillRect(x,42,w,55,PANEL);
                text_at(x+w/2-3,47,num,SKY,PANEL,1);
                text_at(x+w/2-11,61,ch,INK,PANEL,4);
            } else {
                int h=count<=6?29:19,w=40;
                int y=40+(h+2)*(i/3),z=h==29?3:2;
                if (count==10 && i>=6) { x=1+(i-6)*32; y=82; w=30; }
                ST7735S_FillRect(x,y,w,h,PANEL);
                text_at(x+3,y+h/2-4,num,SKY,PANEL,1);
                text_at(x+(w+10-6*z)/2,y+h/2-4*z+1,ch,INK,PANEL,z);
            }
        }
    }
    char b[48];
    ST7735S_FillRect(0,117,128,8,COLOR_BG);
    if (ui.group) Put(Put(b,"EXIT  <  "),tr(T_GROUP));
    else if (bank && group_enabled(0)) Put(b,"0=0    MENU    EXIT");
    else Put(Put(Put(b,"MENU "),tr(T_LAST)),"  EXIT");
    line(117,b,MUTED);
    prompt_line();
}
static void question_summary(void)
{
    char b[48];
    ST7735S_FillRect(0,15,128,8,COLOR_BG);
    char *p=ratio(b,cfg_now.stage,limit());
    if (cfg_now.feedback!=HIDDEN) {
        if (ui.mode==FOCUS) ratio(Put(p," + "),stats.right[2],stats.extra[2]);
        else Put(PutInt(Put(p,"    "),percent()),"%");
    }
    line(15,b,MUTED);
    prompt_line();
}
static void question_screen(void)
{
    char b[48];
    elapsed(b);
    Clear(ui.mode==FOCUS?"FOCUS":"KOCH",b);
    question_summary();
    grid();
    Put(Put(Put(Put(b,"* "),tr(T_AGAIN)),"   = "),tr(T_SKIP));
    line(105,b,INK);
}
static void result_screen(void)
{
    char b[48];
    char right=symbol(ui.last_id), a=ui.last_answer;
    bool ok=right==a, prev=ui.page==PREVIOUS;
    elapsed(b);
    Clear(ui.mode==FOCUS?"FOCUS":"KOCH",b);
    bool hide=ui.offer && cfg_now.feedback!=ALWAYS && !prev;
    if (!hide) {
        line(15,ok?"OK":a?tr(T_WRONG):tr(T_SKIP),ok?TEAL:ROSE);
        card(right);
        letter(Put(Put(b,tr(T_ANSWER)),"  "),a?a:'_');
        line(78,b,ok?TEAL:ROSE);
    } else {
        centered(31,"90%+",TEAL,2);
        score_line(60);
    }
    if (ui.offer && !prev) {
        line(91,tr(T_PASS),GOLD);
        if (cfg_now.stage<limit()) letter(Put(b,"MENU  + "),symbol(cfg_now.stage));
        else Put(b,"MENU");
        line(104,b,TEAL);
        line(117,"1 +1   *   EXIT",MUTED);
    } else {
        if (ui.mode==FOCUS) {
            ratio(b,stats.right[2],stats.extra[2]);
            line(91,b,MUTED);
        } else score_line(91);
        Put(Put(b,"MENU "),prev?tr(T_AGAIN):tr(T_NEXT));
        line(104,b,INK);
        line(117,ui.auto_next?"AUTO    *    EXIT":"*    EXIT",SKY);
    }
}
static void self_screen(void)
{
    char b[48];
    int m=ui.mode-1;
    elapsed(b);
    Clear(m?"COPY 5":"COPY CW",b);
    ratio(b,stats.right[m],stats.extra[m]);
    line(16,b,MUTED);
    if (ui.page==SELF) {
        if (snd.state!=IDLE) line(36,tr(T_HEAR),SKY);
        line(51,tr(T_WRITE),TEAL);
        if (m) centered(67,"_ _ _ _ _",INK,2);
        Put(Put(b,"MENU "),tr(T_SHOW));
        line(99,b,SKY);
    } else {
        /* Marks belong to the learner's notes. Keep the answer itself neutral. */
        line(28,tr(T_CORRECT),TEAL);
        int x=(128-23*ui.count-(ui.word_at ? 10 : 0))/2;
        for (int i=0;i<ui.count;++i) {
            if (ui.word_at && i==ui.word_at) x+=10;
            char a[2]={ui.batch[i],0};
            bool bad=ui.marks & (1u<<i);
            text_at(x+6,42,a,INK,COLOR_BG,2);
            a[0]=(char)('1'+i);
            text_at(x+9,62,a,bad?ROSE:SKY,COLOR_BG,1);
            ST7735S_FillRect(x+3,73,17,3,bad?ROSE:PANEL);
            x+=23;
        }
        line(83,tr(T_MARK),INK);
        line(99,"MENU OK",TEAL);
    }
    line(116,"*    EXIT",MUTED);
}
static void draw(void)
{
    char b[48];
    switch (ui.page) {
    case HOME: home_screen(); break;
    case SETUP: setup_screen(); break;
    case LANG: {
        static const char *const names[8]={"ENGLISH","ESPAÑOL","DEUTSCH","POLSKI","ČEŠTINA","РУССКИЙ","ITALIANO","FRANÇAIS"};
        Clear("LANGUAGE",lang_id[ui.pos]);
        for (int i=0;i<8;++i) setting_row(i+1,names[i],lang_id[i],ui.pos==i);
        line(114,"1-8   MENU   EXIT",MUTED);
        break;
    }
    case BOOK:
    case LEVEL: study_screen(); break;
    case LOG:
    case RANK: table_screen(); break;
    case ASK: question_screen(); break;
    case PREVIOUS:
    case RESULT: result_screen(); break;
    case CHECK:
    case SELF: self_screen(); break;
    case WAITING:
        Clear("KOCH","");
        Put(Put(b,"MENU "),tr(T_NEXT));
        line(47,b,TEAL);
        Put(Put(b,"* "),tr(T_SHOW));
        line(73,b,MUTED);
        line(116,"EXIT",MUTED);
        break;
    case RESET:
        Clear("MORSE KOCH","");
        letter(Put(b,tr(T_ZERO)),'?');
        line(33,b,GOLD);
        score_line(54);
        line(84,"MENU OK    EXIT",INK);
        break;
    case UNSAVED:
        Clear("MORSE KOCH","");
        line(25,tr(T_NOSAVE),ROSE);
        line(52,"6 S > MENU",TEAL);
        line(77,"1 < MENU",SKY);
        line(105,"EXIT",GOLD);
        break;
    }
}

static void enter(void)
{
    memset(&ui,0,sizeof ui);
    memset(&snd,0,sizeof snd);
    const InputFeature_t *in = (const InputFeature_t *)SYS_Feature(SYS_FEATURE_INPUT,1);
    /* Keep a stray press of either PTT from interrupting an exercise where
       supported. No transmit API is used, even without the input feature. */
    if (in && in->size >= offsetof(InputFeature_t,release)+sizeof(in->release)
        && in->claim(INPUT_PTT)) ui.keys = in;
    const StorageFeature_t *s = (const StorageFeature_t *)SYS_Feature(SYS_FEATURE_STORE,1);
    if (s && s->size >= offsetof(StorageFeature_t,save)+sizeof(s->save)) {
        ui.store = s;
#if APPDATA_FEATURE_REV >= 2
        if (s->rev >= 2 && s->size >= offsetof(StorageFeature_t,capacity)+sizeof(s->capacity)
            && s->capacity() < sizeof ui.data) ui.store = 0;
#endif
    }
    if (!ui.store || ui.store->load(RECORD,&ui.data,sizeof ui.data) != sizeof ui.data || !valid()) {
        memset(&ui.data,0,sizeof ui.data);
        cfg_now = (Config){0,2,20,1,600,1200,0,MISTAKES,FORMAT_12,20,2};
    } else if (cfg_now.format!=FORMAT_12) {
        /* Keep stage, language, custom times and checked progress from 1.1.
           Repurpose only the obsolete COPY 1 score and HOLD byte. */
        cfg_now.format=FORMAT_12;
        stats.extra[0]=stats.right[0]=0;
        if (cfg_now.pause==800) cfg_now.pause=1200;
        if (cfg_now.recall==12) cfg_now.recall=20;
        changed();
    }
    ui.last_tick = gAppsUptimeMs;
    go(HOME);
}
static void leave(void)
{
    stop_sound();
    if (ui.page != UNSAVED) (void)save();
    if (ui.keys) ui.keys->release(INPUT_PTT);
}
static AppsResult_t tick(bool full)
{
    uint32_t dt=gAppsUptimeMs-ui.last_tick, sec=ui.session_ms/1000u;
    ui.last_tick=gAppsUptimeMs;
    bool timed=ui.page==ASK || ui.page==RESULT || ui.page==SELF || ui.page==CHECK;
    if (timed && dt<=250 && ui.session_ms<359999000u) ui.session_ms+=dt;
    if (dt>250 && snd.state!=IDLE) {
        stop_sound();
        if (ui.page==ASK) resume_ask();
        else if (ui.page==SELF) self_play();
    }
    bool busy=snd.state!=IDLE;
    pump();
    if (busy && snd.state==IDLE) {
        if (ui.page==ASK) {
            ui.prompt=true;
            if (ui.pending) answer(ui.pending==255 ? 0 : (char)ui.pending);
        } else if (ui.page==SELF) {
            ui.next_ms=gAppsUptimeMs+100u*cfg_now.recall;
            ui.repaint=true;
        }
    }
    if (ui.page==SELF && snd.state==IDLE && cfg_now.autoplay && due(ui.next_ms)) go(CHECK);
    if (ui.page==RESULT && ui.auto_next && due(ui.next_ms)) ask();
    if (ui.changed && ui.store && snd.state==IDLE && ui.page!=UNSAVED && due(ui.save_ms)) {
        if (!save()) ui.save_ms=gAppsUptimeMs+30000u;
    }
    if (full || (ui.repaint && !ui.next_only)) draw();
    else if (ui.page==ASK) {
        if (ui.redraw_grid) grid();
        if (ui.next_only) question_summary();
        else if (ui.prompt) prompt_line();
    }
    if (timed && (sec!=ui.session_ms/1000u || ((full || ui.repaint) && sec>=900))) {
        char b[12];
        elapsed(b);
        UI_TitleRight(b,ui.session_ms>=900000u?GOLD:MUTED);
    }
    ui.repaint=ui.next_only=ui.redraw_grid=ui.prompt=false;
    return APPS_STAY;
}

USER_APP_RX("MORSE KOCH", enter, key, tick, leave,
            "MENU  DRILL / OK\n"
            "UP/DN  STAGE\n"
            "1  SETTINGS\n"
            "2  SYMBOLS\n"
            "3  LOG\n"
            "4  ERROR LIST\n"
            "5  COPY CW\n"
            "6  COPY FIVE\n"
            "9  LANGUAGE\n"
            "0  RESET\n"
            "IN DRILL\n"
            "0-9  ANSWER\n"
            "1-9  GROUP IF >10\n"
            "1-6  SIGN IN GROUP\n"
            "MENU  LAST\n"
            "*  REPLAY\n"
            "=  SKIP\n"
            "EXIT  BACK / QUIT");
