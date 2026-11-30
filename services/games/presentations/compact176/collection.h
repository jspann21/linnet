static void scrub_draw(const GameCanvas *c)
{
    static const uint16_t inks[]={coral,ice,violet};
    frame(c,"Scrub");
    stat(c,58,2,"Stage ",scr_level+1,gold);
    stat(c,125,2,"T ",scr_time,paper);
    for (int i=0; i<3; ++i) {
        int y=26+i*34;
        arcade_panel(c,4,y,168,29,i==scr_focus ? gold : rail);
        arcade_panel(c,6,y+2,164,25,panel);
        char name[2]={(char)('A'+i),0};
        label(c,12,y+7,name,inks[i]);
        if (scr_anchor==i) label(c,23,y+7,"Pin",gold);
        int gate=52+scr_goals[scr_level][i]*7, echo=52+scr_position(i)*7;
        box(c,52,y+14,106,1,rail);
        border(c,gate-4,y+5,9,19,inks[i]);
        arcade_disc(c,echo,y+14,4,paper);
    }
}

static void dial_draw(const GameCanvas *c)
{
    frame(c,"Dial Heist");
    stat(c,94,2,"Lock ",dh_lock+1,gold);
    arcade_disc(c,51,73,42,rail);
    arcade_disc(c,51,73,40,panel);
    for (int i=0; i<32; ++i)
        box(c,polar_x(51,i,37),polar_y(73,i,37),i%4 ? 1 : 2,2,i%4 ? paper : gold);
    int a=dh_dial-8;
    rule(c,51,73,polar_x(51,a,34),polar_y(73,a,34),gold);
    arcade_disc(c,51,73,9,night);
    stat(c,dh_dial<10 ? 48 : 44,66,"",dh_dial,paper);
    stat(c,100,28,"Pin ",dh_stage+1,paper);
    stat(c,100,48,"Tries ",3-dh_misses,coral);
    stat(c,100,68,"Sec ",dh_seconds,gold);
    label(c,100,94,"Signal",ice);
    box(c,100,112,68,7,rail);
    box(c,100,112,(16-dh_distance())*68/16,7,ice);
}

static void mix_draw(const GameCanvas *c)
{
    static const char *const lanes[]={"Kick","Snare","Hat","Lead"};
    static const uint16_t ink[]={coral,ice,gold,violet};
    frame(c,"Mixtape");
    stat(c,67,2,"Bar ",mt_bar+1,gold);
    stat(c,119,2,"Sec ",mt_seconds,paper);
    for (int i=0; i<8; ++i) digit(c,51+i*16,21,i+1,paper);
    for (int i=0; i<4; ++i) {
        int y=40+i*22;
        box(c,3,y,170,20,i==mt_lane ? rail : panel);
        label(c,6,y+3,lanes[i],i==mt_lane ? gold : paper);
        for (int j=0; j<8; ++j) {
            int x=51+j*16;
            if (mt_goal[mt_bar][i]==j) border(c,x-4,y+5,9,10,ink[i]);
            if (mt_placed[i]==j) arcade_disc(c,x,y+10,3,ink[i]);
            if (i==mt_lane && j==mt_cursor) box(c,x-5,y+17,11,2,paper);
        }
    }
}

static void signal_draw(const GameCanvas *c)
{
    frame(c,"Signal");
    stat(c,84,2,"Station ",sg_station+1,ice);
    for (int i=0; i<32; ++i) {
        int distance=i-(sg_frequency[sg_station]+2)/4;
        if (distance<0) distance=-distance;
        int height=8+(i*17+sg_station*13)%9+(distance<5 ? 36-7*distance : 0);
        box(c,8+5*i,85-height,4,height,distance<3 ? ice : rail);
    }
    int x=8+sg_tune*155/127;
    box(c,x,23,2,64,gold);
    stat(c,7,92,"Freq ",sg_tune,paper);
    label(c,79,92,sg_locked ? "Decoding" : sg_rejected ? "No lock" :
          sg_distance()<=1 ? "Ready" : "Tuning",ice);
    for (int i=0; i<4; ++i) box(c,8+40*i,115,36,7,i<sg_progress ? mint : rail);
}

static int city_angle(int sector)
{
    return (sector*32+6)/12-8;
}

static void city_draw(const GameCanvas *c)
{
    frame(c,"Clockwork City");
    stat(c,125,2,"Map ",cc_map+1,gold);
    int progress=cc_route();
    for (int ring=0; ring<3; ++ring) {
        int radius=48-ring*14;
        for (int i=0; i<12; ++i) {
            int a=city_angle(i), b=city_angle(i+1);
            rule(c,polar_x(55,a,radius),polar_y(75,a,radius),
                 polar_x(55,b,radius),polar_y(75,b,radius),ring==cc_focus ? paper : rail);
        }
        int entry=city_angle((cc_entry[cc_map][ring]+cc_rot[ring])%12);
        int exit=city_angle((cc_exit[cc_map][ring]+cc_rot[ring])%12);
        int ix=polar_x(55,entry,radius), iy=polar_y(75,entry,radius);
        int ox=polar_x(55,exit,radius), oy=polar_y(75,exit,radius);
        rule(c,ix,iy,ox,oy,ring<progress ? ice : rail);
        arcade_disc(c,ix,iy,4,ice);
        arcade_disc(c,ix,iy,2,night);
        arcade_disc(c,ox,oy,3,gold);
    }
    int goal=city_angle(cc_destination[cc_map]);
    arcade_disc(c,polar_x(55,goal,10),polar_y(75,goal,10),3,gold);
    box(c,53,21,5,4,paper);
    stat(c,111,29,"Ring ",cc_focus+1,paper);
    stat(c,111,50,"Route ",progress,mint);
    label(c,111,71,"Blue in",ice);
    label(c,111,87,"Gold out",gold);
    stat(c,111,110,"Sec ",cc_seconds,coral);
}

static int pin_x(int x) { return 4+(x-20)*167/280; }
static int pin_y(int y) { return 20+(y-49)*108/157; }
static void pinball_draw(const GameCanvas *c)
{
    frame(c,"Pinball");
    stat(c,54,2,"Pts ",score,gold);
    stat(c,120,2,"Ball ",4-pp_lives,paper);
    border(c,3,19,170,111,violet);
    box(c,75,129,26,1,night);
    for (int i=0; i<3; ++i) {
        int x=pin_x(80+i*80), y=pin_y(82);
        arcade_disc(c,x,y,7,pp_flash && pp_flash_target==i ? gold : pp_targets&(1u<<i) ? rail : ice);
        arcade_disc(c,x,y,4,night);
    }
    for (int i=0; i<10; ++i)
        arcade_disc(c,pin_x(pp_peg_x[i]),pin_y(pp_peg_y[i]),3,i%2 ? violet : gold);
    rule(c,pin_x(26),pin_y(186),pin_x(76),pin_y(204),violet);
    rule(c,pin_x(294),pin_y(186),pin_x(244),pin_y(204),violet);
    rule(c,pin_x(78),pin_y(201),pin_x(133),pin_y(190),ice);
    rule(c,pin_x(242),pin_y(201),pin_x(187),pin_y(190),ice);
    stat(c,7,21,"Kicks ",pp_kicks,paper);
    for (int i=-3; i<=3; ++i)
        box(c,130+(i+3)*5,24,3,i==pp_tilt ? 7 : 3,i==pp_tilt ? gold : rail);
    arcade_disc(c,pin_x(pp_x/16),pin_y(pp_y/16),3,paper);
}
