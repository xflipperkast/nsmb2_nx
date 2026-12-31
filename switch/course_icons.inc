// Compact pictograms for model-only actors. Coordinates use a 32 unit grid.
static void glyph_part(int t,int x,int y,int s){
    int a=parts[t].actor;
    const uint32_t dark=0x203045ff,cream=0xfff9eaff,gold=0xffbc22ff,red=0xef4331ff,
        green=0x32b954ff,blue=0x2483ddff,black=0x17202aff,steel=0x829cb5ff;
#define R(u,v,w,h,r,c) box(x+(u)*s/32,y+(v)*s/32,((w)*s+31)/32,((h)*s+31)/32,(r)*s/32,c)
#define E(u,v) do{R(u,v,6,9,3,cream);R((u)+1,(v)+3,3,5,1,black);}while(0)
    if(a==106){
        R(5,3,22,26,4,dark);for(int i=6;i<26;i+=5)R(7,i,18,3,1,steel);
        R(2,2,28,6,2,red);R(2,24,28,6,2,red);
    }else if(a==165||a==185||a==158||a==232||a==159){
        uint32_t shell=a==158?dark:a==165&&!parts[t].arg?green:red;
        R(5,22,9,7,3,shell);R(20,22,10,7,3,shell);
        R(7,8,24,18,8,dark);R(8,9,22,16,8,shell);R(16,11,9,5,2,0xeefbffff);
        R(6,21,25,4,2,cream);
        if(parts[t].arg!=16&&a!=158){R(1,8,14,13,6,gold);E(5,4);}
        if(a==185){R(22,2,9,12,4,cream);R(19,10,10,6,3,cream);}
        if(a==232||a==159)for(int i=13;i<=27;i+=7)R(i,5,4,8,2,cream);
    }else if(a==29||a==184){
        R(4,24,11,6,3,gold);R(18,24,11,6,3,gold);R(14,0,3,7,1,dark);
        R(9,4,14,5,1,steel);R(3,7,25,20,10,dark);E(6,10);E(13,10);
        if(a==184)R(21,3,10,12,5,cream);

    }else if(a>=171&&a<=183){
        R(13,14,6,16,2,green);R(2,21,13,6,3,green);R(17,19,13,6,3,green);
        R(3,1,25,18,8,a==179||a==180?steel:red);R(9,3,5,5,2,cream);
        R(20,5,4,4,2,cream);R(2,9,20,7,3,cream);R(2,11,18,3,1,black);
        if(a==177||a==178||a==171)R(0,10,7,7,3,gold);
    }else if((a>=194&&a<=200)||a==3||a==89||a==83){
        R(22,9,10,16,4,gold);R(9,2,11,10,4,cream);
        R(2,6,24,22,10,a==83?steel:a==89||a==3?blue:red);
        R(4,20,17,7,3,cream);E(5,9);R(0,16,7,6,3,gold);R(14,12,10,6,3,cream);
    }else if(a==95||a==96||a==110||a==111){
        for(int i=4;i<28;i+=7)R(i,19,4,11,2,steel);
        R(3,2,26,23,11,steel);R(5,3,22,20,10,cream);R(5,10,20,9,4,dark);E(7,10);E(15,10);
    }else if(a==76||a==77||a==9){
        R(1,1,30,30,4,dark);R(3,3,26,26,3,steel);R(5,7,22,12,4,dark);
        E(7,9);E(18,9);R(7,21,18,5,2,cream);R(8,23,16,1,0,black);

    }else if(a>=115&&a<=119){
        if(a<=117){R(7,3,18,28,2,dark);R(10,9,3,19,1,steel);}
        R(1,3,30,17,7,black);R(5,5,21,3,1,steel);E(6,7);R(25,2,5,19,1,dark);
    }else if(a==124||a==123||a==321){
        R(12,12,8,19,2,gold);R(1,3,30,16,8,a==321?blue:a==123?green:red);
        R(4,10,5,6,2,cream);R(12,5,8,8,4,cream);R(23,10,5,6,2,cream);
    }else if(a>=31&&a<=34){
        R(8,10,19,19,7,gold);R(1,13,16,10,5,gold);E(7,8);
        R(5,1,21,9,4,a==31?blue:a==32?red:a==33?green:dark);R(2,8,24,3,1,cream);
        R(24,12,3,18,1,0x854921ff);R(20,12,11,7,2,dark);
    }else if(a==109){
        R(13,15,6,17,1,0x884b24ff);R(1,2,30,21,4,0x8e501fff);R(3,4,26,17,3,gold);
        int d=parts[t].arg;
        if(d==2)R(14,7,4,12,1,red);else R(6,11,20,4,1,red);
        for(int i=0;i<7;i++){
            if(d==2)R(15-i,6+i,2+i*2,2,0,red);
            else R(d?5+i:24-i,12-i,2,2+i*2,0,red);
        }
    }else if(a==209||a==210||a==239||a==108){
        for(int i=0;i<6;i++){
            R(14,1+i*5,4,6,1,a==239?green:gold);
            if(a==239)R(i%2?17:4,1+i*5,11,5,2,green);
            else if(a==108||a==210)R(1+i*5,14,6,4,1,steel);
        }

    }else if(a==12||a==13||a==15||a==14||a==1||a==2||a==11||a==242){
        uint32_t c=a==12?red:a==13?0x9c44d9ff:a==14?steel:blue;
        R(1,15,30,14,3,c);
        for(int i=1;i<30;i+=10){R(i,10,10,10,5,c);R(i+2,12,6,2,1,cream);}
        R(6,23,19,2,1,cream);
        if(a==1||a==242||a==2||a==11)for(int j=0;j<3;j++)R(3+j*9,j%2?0:4,6,6,3,blue);
    }else if(a==35||a==36||a==78||a==82||a==113||(a>=4&&a<=7)||a==19){
        for(int i=0;i<5;i++)R(3+i*4,2+i,6,16,3,red);
        R(3,8,26,22,10,red);R(6,12,20,16,8,gold);E(9,13);E(17,13);
    }else if(t>=110&&t<134){
        int c=a==191||a==308?gold:a==193||a==313?blue:a==190?red:steel;
        R(0,11,32,12,4,dark);R(1,12,30,8,3,c);
        for(int j=3;j<30;j+=7)R(j,13,4,4,2,cream);
        if(a==144){R(4,4,25,3,1,red);R(4,2,4,7,2,red);R(25,2,4,7,2,red);}
        if(a==145){R(14,0,4,11,2,red);R(14,23,4,9,2,red);}

    }else if(a==92||a==322||a==234||a==236||a==270||a==271||a==279||a==63||a==64){
        uint32_t c=a==270||a==271?0x66ccffff:a==279?red:steel;
        R(1,1,30,30,15,dark);R(3,3,26,26,13,c);
        if(a==92||a==322){R(10,10,12,12,6,dark);R(14,14,4,4,2,gold);}
        else R(7,6,9,7,3,cream);
    }else if(a==99||a==213){
        for(int i=1;i<=3;i++){R(i*6,7*i,12,11,5,gold);R(i*6+3,7*i+2,5,4,2,red);}
        R(0,2,17,17,8,gold);E(3,4);R(0,11,7,6,3,red);
    }else{
        uint32_t c=a==91?green:a==104?gold:a==16?blue:dark;
        if(a==8||a==140||a==323){R(0,4,10,13,4,steel);R(22,4,10,13,4,steel);}
        if(a==240||a==51||a==16){
            for(int i=4;i<30;i+=8){R(i,1,4,30,2,black);R(1,i,30,4,2,black);}
        }
        R(4,4,24,24,12,c);E(7,8);E(16,8);
        R(9,20,13,4,2,a==244?cream:gold);
    }
#undef E
#undef R
}
