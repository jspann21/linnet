static void lives(const GameCanvas *c, int x, int y, int count)
{
    for (int i=0; i<count; ++i) arcade_disc(c, x+9*i, y, 3, coral);
}

static void comet_draw(const GameCanvas *c)
{
    frame(c, names[game]);
    stat(c, 82, 2, "", score, gold);
    lives(c, 147, 9, hearts);
    for (int i=0; i<28; ++i)
        box(c, (i*73+3)%176, 25+(i*41+last_tick/70000)%106, 1, 1, rail);
    for (int i=0; i<12; ++i) {
        if (!rock[i].live) continue;
        int x=rock[i].x*176/320, y=25+(rock[i].y-55)*104/152;
        int r=(rock[i].size*176+160)/320;
        if (y-r < 22) continue;
        rule(c, x, y-r, x+2, y-r-3, rail);
        arcade_disc(c, x, y, r, coral);
        arcade_disc(c, x-1, y-1, r/2, gold);
    }
    int x=ship*176/320, y=25+(182-55)*104/152;
    if ((int32_t)(last_tick-invulnerable_until)<0) {
        arcade_disc(c,x,y,12,ice);
        arcade_disc(c,x,y,11,night);
    }
    for (int dy=0; dy<12; ++dy)
        box(c, x-dy/2, y-7+dy, 1+2*(dy/2), 1, dy<7 ? paper : ice);
    box(c, x-1, y+5, 3, 4, gold);
    box(c, 0, 18, 176, 4, rail);
    box(c, 0, 18, energy*176/100, 4, ice);
    box(c, 70, 18, 1, 4, paper);
    if (shield_failed && (int32_t)(shield_notice_until-last_tick)>0)
        center(c, 88, 23, "Shield needs 40%", gold);
}

static void pulse_draw(const GameCanvas *c)
{
    static const char *const pads[]={"Nova","Orbit","Prism","Echo"};
    static const uint16_t ink[]={coral,ice,gold,violet};
    frame(c, games_phase==WATCH ? "Watch" : games_phase==MISTAKE ? "Watch again" : "Your turn");
    stat(c, 76, 2, "Rd ", level, gold);
    lives(c,147,9,hearts);
    for (int i=0; i<4; ++i) {
        int x=4+85*(i==1 || i==2), y=23+49*(i>=2);
        bool lit=flash==i+1, active=games_phase==PLAY && focus==i;
        arcade_panel(c,x,y,82,45,active ? paper : lit ? ink[i] : rail);
        arcade_panel(c,x+2,y+2,78,41,lit ? ink[i] : panel);
        center(c,x+41,y+15,pads[i],lit ? night : ink[i]);
        if (active) box(c,x+31,y+34,20,2,paper);
    }
    unsigned done=entered==255 ? 0 : entered+(games_phase==WATCH && flash);
    for (unsigned i=0; i<level; ++i) {
        int step=168/level;
        box(c,4+i*step,123,step-1,4,i<done ? ice : rail);
    }
}

static void brick_draw(const GameCanvas *c)
{
    static const uint16_t inks[]={ice,gold,violet};
    frame(c, "Brick");
    stat(c, 45, 2, "Wall ", br_level+1, paper);
    stat(c, 97, 2, "", score, gold);
    lives(c,147,9,br_lives);
    for (int r=0; r<BR_ROWS; ++r) for (int col=0; col<BR_COLS; ++col) {
        int hp=br_bricks[r*BR_COLS+col];
        if (!hp) continue;
        int x=4+col*21, y=19+(BR_WALL_TOP+r*BR_CELL_H)*111/170;
        box(c,x,y,20,5,inks[hp-1]);
        box(c,x+1,y,18,1,paper);
    }
    int x=4+(br_paddle-BR_PADDLE_HALF)*168/256;
    arcade_panel(c,x,19+BR_PADDLE_Y*111/170,2*BR_PADDLE_HALF*168/256,5,ice);
    arcade_disc(c,4+(br_ball_x>>8)*168/256,19+(br_ball_y>>8)*111/170,3,paper);
}

static int polar_x(int center_x, int angle, int radius)
{
    return center_x+ex_sin32[(angle+8)&31]*radius/127;
}

static int polar_y(int center_y, int angle, int radius)
{
    return center_y+ex_sin32[angle&31]*radius/127;
}

static void vortex_draw(const GameCanvas *c)
{
    frame(c, "Vortex");
    stat(c, 54, 2, "Wave ", vx_wave, paper);
    stat(c, 123, 2, "", score, gold);
    for (int r=48; r>=16; r-=16) {
        arcade_disc(c,88,75,r,rail);
        arcade_disc(c,88,75,r-1,night);
    }
    arcade_disc(c,88,75,6,violet);
    lives(c,8,27,vx_lives);
    for (int i=0; i<10; ++i) {
        if (!vx_enemy[i].live) continue;
        int a=vx_enemy[i].angle>>3, r=vx_enemy[i].radius/2;
        arcade_disc(c,polar_x(88,a,r),polar_y(75,a,r),4,
                    vx_enemy[i].kind==0 ? coral : vx_enemy[i].kind==1 ? gold : violet);
    }
    for (int i=0; i<6; ++i) {
        if (!vx_shot[i].live) continue;
        int a=vx_shot[i].angle>>3, r=vx_shot[i].radius/2;
        arcade_disc(c,polar_x(88,a,r),polar_y(75,a,r),2,ice);
    }
    arcade_disc(c,polar_x(88,vx_angle>>3,48),polar_y(75,vx_angle>>3,48),5,ice);
}

static const uint16_t blocks[]={ice,gold,violet,coral,0x4edb,mint,0xfb6c};
static void piece(const GameCanvas *c, int x, int y, uint16_t bits, uint16_t ink, bool ghost)
{
    for (int i=0; i<16; ++i) if (bits & (0x8000u>>i)) {
        int left=x+i%4*7, top=y+i/4*7;
        if (ghost) border(c,left,top,6,6,ink);
        else box(c,left,top,6,6,ink);
    }
}

static void falling_draw(const GameCanvas *c)
{
    /* All 18 rows fit beside the HUD at seven pixels per square. */
    box(c,0,0,176,132,night);
    border(c,3,2,72,128,rail);
    for (int i=0; i<180; ++i) if (fb_board[i])
        box(c,4+i%10*7,3+i/10*7,6,6,blocks[fb_board[i]-1]);
    int ghost=fb_y;
    while (!fb_hit(fb_x,ghost+1,fb_rot)) ++ghost;
    piece(c,4+fb_x*7,3+ghost*7,fb_shape[fb_piece][fb_rot],rail,true);
    piece(c,4+fb_x*7,3+fb_y*7,fb_shape[fb_piece][fb_rot],blocks[fb_piece],false);
    label(c,83,5,"Next piece",paper);
    piece(c,86,23,fb_shape[fb_next][0],blocks[fb_next],false);
    stat(c,83,59,"Level ",fb_level,gold);
    stat(c,83,80,"Lines ",fb_lines,ice);
    stat(c,83,102,"Pts ",score,paper);
}

static void snake_draw(const GameCanvas *c)
{
    frame(c,"Snake");
    stat(c,51,2,"Pts ",score,gold);
    stat(c,113,2,"Best ",best[SNAKE],mint);
    border(c,7,25,162,98,rail);
    for (int i=sn_len-1; i>=0; --i) {
        int x=8+8*sn_x[i], y=26+8*sn_y[i];
        box(c,x,y,7,7,i ? mint : paper);
        if (!i) box(c,x+(sn_dir==2 ? 1 : 4),y+(sn_dir==3 ? 1 : 4),2,2,night);
    }
    arcade_disc(c,11+8*sn_food_x,29+8*sn_food_y,3,coral);
}
