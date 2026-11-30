/* Native game layouts for a 176 x 132 canvas. Coordinates are physical pixels. */
typedef struct ln_ui_canvas_context GameCanvas;
enum {
    night = 0x0845, panel = 0x192b, rail = 0x424f, paper = 0xffde,
    ice = 0x77de, mint = 0x87d4, gold = 0xff0d, coral = 0xfbae, violet = 0xc47f
};

static void label(const GameCanvas *c, int x, int y, const char *s, uint16_t ink)
{
    arcade_text(c, x, y, s, ink, false);
}

static void center(const GameCanvas *c, int x, int y, const char *s, uint16_t ink)
{
    arcade_center(c, x, y, s, ink, false, 1);
}

static void stat(const GameCanvas *c, int x, int y, const char *prefix, uint32_t value, uint16_t ink)
{
    char line[32], *end = line;
    append(&end, prefix);
    number(&end, value);
    *end = 0;
    label(c, x, y, line, ink);
}

static void frame(const GameCanvas *c, const char *title)
{
    box(c, 0, 0, 176, 132, night);
    box(c, 0, 0, 176, 18, panel);
    label(c, 4, 2, title, paper);
}

static void border(const GameCanvas *c, int x, int y, int w, int h, uint16_t ink)
{
    box(c, x, y, w, 1, ink);
    box(c, x, y+h-1, w, 1, ink);
    box(c, x, y, 1, h, ink);
    box(c, x+w-1, y, 1, h, ink);
}

static void rule(const GameCanvas *c, int x, int y, int x1, int y1, uint16_t ink)
{
    int dx = x1>x ? x1-x : x-x1, dy = y1>y ? y1-y : y-y1;
    int sx = x<x1 ? 1 : -1, sy = y<y1 ? 1 : -1, error = dx-dy;
    for (;;) {
        box(c, x, y, 1, 1, ink);
        if (x==x1 && y==y1) break;
        int twice = 2*error;
        if (twice > -dy) { error -= dy; x += sx; }
        if (twice < dx) { error += dx; y += sy; }
    }
}

/* A title, three lines of instructions and an action all use the normal UI font. */
static void card(const GameCanvas *c, const char *title, const char *a, const char *b,
                 const char *d, const char *action, uint16_t accent)
{
    frame(c, names[game]);
    arcade_panel(c, 4, 22, 168, 106, panel);
    box(c, 10, 27, 3, 15, accent);
    label(c, 18, 27, title, accent);
    label(c, 11, 49, a, paper);
    label(c, 11, 65, b, paper);
    label(c, 11, 81, d, paper);
    arcade_panel(c, 11, 101, 154, 21, accent);
    center(c, 88, 105, action, night);
}

static void choices(const GameCanvas *c, const char *title, const char *const *items,
                    int count, int selected)
{
    frame(c, title);
    int step = count > 4 ? 18 : 24;
    int top = (132-18-count*step)/2+18;
    for (int i=0; i<count; ++i) {
        int y=top+i*step;
        arcade_panel(c, 8, y, 160, step-2, i==selected ? gold : panel);
        label(c, 16, y+(step-15)/2, items[i], i==selected ? night : paper);
    }
}

static const uint16_t accents[GAME_COUNT] = {
    ice, violet, mint, gold, coral, ice, violet, gold, ice, mint, mint, gold,
    ice, gold, coral, ice, mint, violet
};
static const char *const instructions[GAME_COUNT][3] = {
    {"Dodge the meteors.", "Wheel steers the ship.", "Select raises a shield."},
    {"Watch the lights in order.", "Wheel chooses a pad.", "Select repeats a light."},
    {0}, {0},
    {"Break all six walls.", "Wheel moves the paddle.", "Keep the ball in play."},
    {0},
    {"Defend the core.", "Wheel moves around it.", "Select fires inward."},
    {0},
    {"Wheel moves the piece.", "Select rotates it.", "Next: drop. Prev: slam."},
    {0},
    {"Eat food to grow.", "Wheel turns left or right.", "Select boosts your speed."},
    {0},
    {"Wheel moves time.", "Prev / Next picks an echo.", "Pin one. Match all three."},
    {"Wheel turns the dial.", "Prev / Next fine-tunes.", "Select at full signal."},
    {"Prev / Next picks a loop.", "Wheel chooses the beat.", "Select places the beat."},
    {"Wheel tunes the signal.", "Prev / Next fine-tunes.", "Select locks the peak."},
    {"Prev / Next picks a ring.", "Wheel joins blue to gold.", "Select tests the route."},
    {"Wheel tilts the table.", "Select kicks the ball.", "Light all three targets."}
};

static void intro(const GameCanvas *c)
{
    const char *const *lines = instructions[game];
    static const char *const goals[GAME_COUNT]={
        "Meteor field", "Repeat the pattern", 0, 0, "Clear the wall", 0, "Protect the core", 0,
        "Complete a line", 0, "Follow the food", 0, "Align the echoes", "Open the lock",
        "Match four loops", "Find the station", "Open the route", "Clear the targets"
    };
    card(c, goals[game], lines[0], lines[1], lines[2], "Select to start", accents[game]);
}

/* Return one line measured with the same glyph advances used for drawing. */
static const char *text_line(char out[48], const char *s, int available)
{
#if defined(LN_GAME_PACKAGE_ID)
    const struct ln_ui_font *font=package_host->font;
#else
    const struct ln_ui_font *font=&ln_ui_font;
#endif
    int n=0, width=0, last_space=0;
    while (s[n] && n<47) {
        unsigned glyph=(unsigned char)s[n]-font->first;
        int advance=glyph>=font->count ? 0 : font->advances ? font->advances[glyph] : font->advance;
        if (width+advance>available) break;
        width+=advance;
        if (s[n]==' ') last_space=n;
        ++n;
    }
    if (s[n] && last_space && s[n]!=' ') n=last_space;
    for (int i=0; i<n; ++i) out[i]=s[i];
    out[n]=0;
    s+=n;
    while (*s==' ') ++s;
    return s;
}

static void result_card(const GameCanvas *c, const char *title, const char *detail, const char *action)
{
    char first[48], second[48], result[32], *end=result;
    const char *rest=text_line(first,detail,153);
    text_line(second,rest,153);
    append(&end,"Score ");
    number(&end,score);
    append(&end,"   Best ");
    number(&end,best[game]);
    *end=0;
    card(c,title,first,second,result,action,accents[game]);
}

#include "services/games/presentations/compact176/arcade.h"
#include "services/games/presentations/compact176/puzzles.h"
#include "services/games/presentations/compact176/collection.h"

void ln_games_draw(const GameCanvas *c)
{
    if (game >= BRICK && game <= WORD_SEARCH) {
        if (ex_phase==EX_READY) { intro(c); return; }
        if (ex_phase==EX_PAUSED) {
            card(c, "Paused", instructions[game][0] ? instructions[game][0] : "Board paused.",
                 instructions[game][1] ? instructions[game][1] : "Select places a disc.",
                 "", "Play to resume", accents[game]);
            return;
        }
        if (ex_phase==EX_WON || ex_phase==EX_LOST || ex_phase==EX_REVEAL) {
            result_card(c, ex_phase==EX_WON ? "Complete!" : ex_phase==EX_REVEAL ? "Draw" : "Game over",
                        "", "Select to play again");
            return;
        }
    } else if (game!=SOLITAIRE && game!=SUDOKU) {
        if (games_phase==ARCADE_READY || games_phase==CW_INTRO || games_phase==SCR_INTRO) {
            intro(c); return;
        }
        if (games_phase==PAUSED) {
            card(c, "Paused", instructions[game][0], instructions[game][1],
                 game>=SCRUB ? "Select restarts." : instructions[game][2],
                 "Play to resume", accents[game]);
            return;
        }
        if (games_phase==CW_CLEAR || games_phase==SCR_CLEAR || games_phase==WON ||
            games_phase==LOST || games_phase==PP_SERVE) {
            bool next = games_phase==CW_CLEAR || games_phase==SCR_CLEAR;
            const char *detail = game==SIGNAL ? sg_messages[sg_station] : "";
            result_card(c, next ? "Stage clear" : games_phase==PP_SERVE ? "Next ball" :
                        games_phase==WON ? "Complete!" : "Game over", detail,
                        next ? "Select to continue" : games_phase==PP_SERVE ? "Select to launch" : "Select to play again");
            return;
        }
    }
    switch (game) {
    case COMET: comet_draw(c); break;
    case PULSE: pulse_draw(c); break;
    case SOLITAIRE: solitaire_draw(c); break;
    case SUDOKU: sudoku_draw(c); break;
    case BRICK: brick_draw(c); break;
    case MUSIC_QUIZ: quiz_draw(c); break;
    case VORTEX: vortex_draw(c); break;
    case MINESWEEPER: mines_draw(c); break;
    case FALLING: falling_draw(c); break;
    case REVERSI: reversi_draw(c); break;
    case SNAKE: snake_draw(c); break;
    case WORD_SEARCH: words_draw(c); break;
    case SCRUB: scrub_draw(c); break;
    case DIAL_HEIST: dial_draw(c); break;
    case MIXTAPE: mix_draw(c); break;
    case SIGNAL: signal_draw(c); break;
    case CLOCKWORK_CITY: city_draw(c); break;
    case POCKET_PINBALL: pinball_draw(c); break;
    }
}
