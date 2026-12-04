static void suit(const GameCanvas *c, int x, int y, int which, uint16_t ink)
{
    static const uint8_t bits[4][7]={
        {12,30,12,63,63,12,30}, {8,28,62,127,62,28,8},
        {54,127,127,62,28,8,0}, {8,28,62,127,119,8,28}
    };
    for (int r=0; r<7; ++r) for (int col=0; col<7; ++col)
        if (bits[which][r] & (64>>col)) box(c,x+col,y+r,1,1,ink);
}

static void playing_card(const GameCanvas *c, int x, int y, int value, int h)
{
    static const char *const ranks[]={"A","2","3","4","5","6","7","8","9","10","J","Q","K"};
    box(c,x,y,22,h,paper);
    uint16_t ink=sol_red(value) ? 0xa841 : night;
    label(c,x+1,y,ranks[sol_rank(value)-1],ink);
    suit(c,x+14,y+3,sol_suit(value),ink);
}

static void pile_edge(const GameCanvas *c, int x, int y, int h, int spot, int depth)
{
    bool cursor=sol_cursor==spot && (spot<6 || sol_depth==depth);
    bool held=sol_source==spot && (spot<6 || sol_source_depth==depth);
    if (cursor || held || sol_can_place(spot))
        border(c,x-1,y-1,24,h+2,cursor ? gold : held ? ice : mint);
}

static void solitaire_draw(const GameCanvas *c)
{
    if (games_phase==PAUSED) {
        static const char *const menu[]={"Resume game","Undo last move","New deal"};
        choices(c,"Solitaire",menu,3,sol_menu);
        return;
    }
    if (games_phase==SOL_CONFIRM || games_phase==WON) {
        card(c,games_phase==WON ? "Deal complete" : "New deal?",
             games_phase==WON ? "All four suits are home." : "Replace this deal and undo",
             games_phase==WON ? "" : "history? Menu cancels.","","Select for new deal",mint);
        return;
    }
    const char *hint=sol_message ? sol_message : sol_source!=255 ? "Select a destination" :
                     sol_cursor==0 ? "Select to draw" : "Select to pick up";
    char line[48];
    const char *rest=text_line(line,hint,168);
    int visible=*rest ? 3 : 4;
    frame(c,"Solitaire");
    stat(c,103,2,"Moves ",sol_moves,gold);
    for (int i=0; i<6; ++i) {
        int x=2+(i+(i>=2))*25, y=21;
        int value=sol_visible_card(i,0);
        box(c,x,y,22,21,panel);
        if (i==0 && sol_stock_count) {
            box(c,x+1,y+1,20,19,0x32d0);
            stat(c,x+3,y+3,"",sol_stock_count,paper);
        } else if (value!=255) playing_card(c,x,y,value,21);
        else if (i>=2) suit(c,x+8,y+6,i-2,mint);
        else if (i==0) center(c,x+11,y+3,"<>",gold);
        pile_edge(c,x,y,21,i,0);
    }
    for (int col=0; col<7; ++col) {
        int spot=col+6, x=2+25*col, y=48, hidden=sol_hidden[col], count=sol_count[col];
        for (int i=0; i<hidden; ++i) {
            box(c,x,y,22,2,0x3290); ++y;
        }
        if (hidden) y+=2;
        /* Keep complete rank labels and scroll long columns with the cursor. */
        int first=count-visible;
        if (sol_cursor==spot && first>sol_depth) first=sol_depth;
        if (first<hidden) first=hidden;
        if (first>hidden) { box(c,x+5,y,12,1,ice); y+=2; }
        if (!count) { border(c,x,y,22,20,rail); center(c,x+11,y+2,"K",mint); }
        for (int i=first; i<count && i<first+visible; ++i) {
            int h=i+1==count ? 16 : 13;
            playing_card(c,x,y,sol_tableau[col][i],h);
            pile_edge(c,x,y,h,spot,i);
            y+=14;
        }
        if (!count) pile_edge(c,x,y,20,spot,0);
    }
    label(c,4,*rest ? 105 : 116,line,ice);
    if (*rest) label(c,4,118,rest,ice);
}

static void digit(const GameCanvas *c, int x, int y, int n, uint16_t ink)
{
    char s[2]={(char)('0'+n),0};
    center(c,x,y,s,ink);
}

static void sudoku_draw(const GameCanvas *c)
{
    if (games_phase==SUDOKU_LEVEL) { choices(c,"Sudoku difficulty",sud_levels,4,sud_choice); return; }
    if (games_phase==SUDOKU_MENU) {
        static const char *const items[]={"Resume","Hint","Check puzzle","Restart","Difficulty","Return to Games"};
        choices(c,"Sudoku",items,6,sud_menu); return;
    }
    char time[8];
    sud_time(time);
    if (games_phase==SUDOKU_CONFIRM || games_phase==WON) {
        card(c,games_phase==WON ? "Puzzle complete" : sud_confirm==1 ? "Restart puzzle?" :
             sud_confirm==2 ? "Change difficulty?" : "Return to Games?",
             games_phase==WON ? time : "Lose current progress?",games_phase==WON ? "" : "Menu or Play cancels.",
             "",games_phase==WON ? "Select for new puzzle" : "Select to confirm",gold);
        return;
    }
    frame(c,sud_message ? sud_message : "Sudoku");
    for (int i=0; i<81; ++i) {
        int r=i/9, col=i%9, x=1+13*col, y=15+13*r;
        uint16_t bg=((r/3+col/3)&1) ? 0xd6fb : paper;
        if (sud_cursor/9==r || sud_cursor%9==col) bg=0xd733;
        if (i==sud_cursor) bg=gold;
        box(c,x,y,13-(col%3==2),13-(r%3==2),bg);
        if (sud_board[i]) digit(c,x+6,y-1,sud_board[i],sud_given[i] ? night : 0x0332);
        else if (sud_notes[i]) for (int j=0; j<9; ++j)
            if (sud_notes[i]&(1u<<j)) box(c,x+2+3*(j%3),y+2+3*(j/3),2,2,rail);
        if (i==sud_cursor) border(c,x,y,13,13,0x9a00);
    }
    center(c,147,22,sud_levels[sud_level],gold);
    center(c,147,38,time,paper);
    if (games_phase==SUDOKU_PICK) {
        for (int i=0; i<10; ++i) {
            int x=119+(i%2)*28, y=53+(i/2)*15;
            box(c,x,y,26,14,i==sud_picker ? gold : panel);
            if (i) digit(c,x+13,y,i,i==sud_picker ? night : paper);
            else center(c,x+13,y,"X",i==sud_picker ? night : paper);
        }
    } else {
        center(c,147,55,sud_pencil ? "Pencil" : "Number",ice);
        if (sud_notes[sud_cursor]) {
            for (int j=0; j<9; ++j) if (sud_notes[sud_cursor]&(1u<<j))
                digit(c,123+j%3*18,74+j/3*15,j+1,paper);
        } else {
            stat(c,120,76,"Left ",sud_blanks(),paper);
            stat(c,120,94,"Errors ",sud_errors,coral);
        }
    }
}

static int window_start(int cursor, int total, int visible)
{
    int first=cursor-visible/2;
    if (first>total-visible) first=total-visible;
    return first>0 ? first : 0;
}

static void mines_draw(const GameCanvas *c)
{
    if (ex_phase==EX_LEVEL) {
        static const char *const levels[]={"Easy     10 mines","Medium     20 mines","Hard     40 mines"};
        choices(c,"Minesweeper",levels,3,ex_choice); return;
    }
    int flags=0;
    for (int i=0; i<ms_w*ms_h; ++i) flags+=ms_flag[i];
    frame(c,"Mines");
    stat(c,47,2,"Left ",flags<ms_total ? ms_total-flags : 0,gold);
    stat(c,110,2,"Sec ",ms_elapsed,ice);
    int cols=ms_w<14 ? ms_w : 14, rows=9;
    int left=window_start(ms_cursor%ms_w,ms_w,cols), top=window_start(ms_cursor/ms_w,ms_h,rows);
    int x0=(176-cols*12)/2;
    for (int r=0; r<rows; ++r) for (int col=0; col<cols; ++col) {
        int id=(r+top)*ms_w+col+left, x=x0+col*12, y=21+r*12;
        box(c,x,y,11,11,ms_open[id] ? panel : rail);
        if (ms_flag[id]) { box(c,x+3,y+2,1,8,paper); box(c,x+4,y+2,5,4,coral); }
        else if (ms_open[id] && ms_mine[id]) arcade_disc(c,x+5,y+5,4,coral);
        else if (ms_open[id] && ms_adj(id)) digit(c,x+5,y-2,ms_adj(id),ice);
        if (id==ms_cursor) border(c,x-1,y-1,13,13,gold);
    }
    if (top) box(c,84,18,8,2,ice);
    if (top+rows<ms_h) box(c,84,130,8,2,ice);
    if (left) box(c,0,69,2,8,ice);
    if (left+cols<ms_w) box(c,174,69,2,8,ice);
}

static void reversi_draw(const GameCanvas *c)
{
    int black=0, white=0;
    box(c,0,0,176,132,night);
    for (int i=0; i<64; ++i) {
        int x=3+i%8*15, y=6+i/8*15;
        box(c,x,y,14,14,0x1368);
        if (rv_board[i]) {
            arcade_disc(c,x+7,y+7,6,rv_board[i]==1 ? rail : paper);
            arcade_disc(c,x+7,y+7,5,rv_board[i]==1 ? night : 0xdefb);
            black+=rv_board[i]==1; white+=rv_board[i]==2;
        } else if (rv_flips(i,1,false)) arcade_disc(c,x+7,y+7,2,mint);
        if (i==rv_last) box(c,x+1,y+1,3,2,ice);
        if (i==rv_cursor) border(c,x,y,14,14,gold);
    }
    label(c,127,8,"Reversi",mint);
    label(c,127,34,"You",paper); stat(c,127,48,"",black,gold);
    label(c,127,71,"Linnet",paper); stat(c,127,85,"",white,ice);
    if (rv_pass) label(c,127,110,rv_pass==1 ? "Pass" : "AI pass",gold);
}

static void words_draw(const GameCanvas *c)
{
    if (ex_phase==EX_LEVEL) {
        static const char *const levels[]={"Easy     5 words","Medium     7 words","Hard     9 words"};
        choices(c,"Word Search",levels,3,ex_choice); return;
    }
    int target=0;
    while (target<ws_count && (ws_found_mask&(1u<<target))) ++target;
    frame(c,target<ws_count ? ws_words[ws_level][target] : "All found");
    stat(c,105,2,"Left ",ws_count-ws_found,gold);
    int height=ws_h==8 ? 14 : 11, width=ws_w<=10 ? 16 : 14;
    int x0=(176-ws_w*width)/2, y0=20;
    for (int i=0; i<ws_w*ws_h; ++i) {
        int x=x0+(i%ws_w)*width, y=y0+(i/ws_w)*height;
        bool active=i==ws_cursor, marked=ws_cell_preview(i) || i==ws_anchor;
        box(c,x,y,width-1,height,active ? gold : marked ? ice : ws_cell_found(i) ? 0x144b : panel);
        char s[2]={ws_grid[i],0};
        center(c,x+width/2,y+(height-14)/2,s,active || marked ? night : paper);
    }
}

static void quiz_draw(const GameCanvas *c)
{
#if defined(LINNET_AUDIO)
    if (mq_unavailable || ex_phase==EX_LOADING) {
        card(c,mq_unavailable ? "Music unavailable" : "Loading clue",
             mq_unavailable ? "Add four different songs" : "Preparing your next clip.",
             mq_unavailable ? "to your music library." : "","","Select to retry",ice);
        return;
    }
    frame(c,mq_answered ? mq_focus==mq_correct ? "Correct!" : "Correct answer" :
          mq_clip_paused ? "Clip ended" : "Name this song");
    stat(c,112,2,"Round ",mq_round+1,gold);
    int expanded=mq_answered ? mq_correct : mq_focus, y=21;
    for (int i=0; i<4; ++i) {
        bool selected=i==expanded;
        int h=selected ? 45 : 20;
        arcade_panel(c,4,y,168,h,selected ? mq_answered ? mint : gold : panel);
        const char *rest=mq_answer[i];
        char lines[3][48];
        int count=0;
        while (count<(selected ? 3 : 1) && *rest) {
            rest=text_line(lines[count++],rest,158);
        }
        for (int row=0; row<count; ++row)
            label(c,9,y+(h-13*count)/2+row*13,lines[row],selected ? night : paper);
        y+=h+1;
    }
#else
    card(c,"Music Quiz","Add music to play.","","","Menu for Games",ice);
#endif
}
