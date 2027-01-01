#ifndef WHDGET_SOURCE_H
#define WHDGET_SOURCE_H
#define WHDGET_DEFAULT_DAT "https://ftp2.grandis.nu/turran/FTP/Retroplay%20WHDLoad%20Packs/"
static inline const char *whdget_default_archives(unsigned i){
    static const char *const urls[]={
        WHDGET_DEFAULT_DAT "Commodore_Amiga_-_WHDLoad_-_Games/",
        WHDGET_DEFAULT_DAT "Commodore_Amiga_-_WHDLoad_-_Demos/",
        WHDGET_DEFAULT_DAT "Commodore_Amiga_-_WHDLoad_-_Games_-_Beta_%26_Unofficial/",
        WHDGET_DEFAULT_DAT "Commodore_Amiga_-_WHDLoad_-_Demos_-_Beta_%26_Unofficial/",
        WHDGET_DEFAULT_DAT "Commodore_Amiga_-_WHDLoad_-_Magazines/"
    };
    return i<5?urls[i]:0;
}
#endif
