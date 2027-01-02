/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
/* Ready-to-copy library: adapted from the cookbook. Use ordinary shell-quoted
 * macro arguments directly; never interpolate them into a second sh -c string.
 * Keep the complete original cookbook available separately as reference. */
typedef struct {
    const char *category,*label,*description,*command,*programs,*packages;
} ScriptRecipe;
static const char *recipe_categories[]={
    "All categories","File management","Amiga tools","Archives","Audio & video","Images","Maintenance",NULL
};
static const ScriptRecipe script_recipes[]={
    {"File management","Copy Paths","Copy selected Linux paths to the Wayland clipboard.",
     "set -- %F; [ \"$#\" -gt 0 ] || exit 1; printf '%%s\\n' \"$@\" | wl-copy","wl-copy","wl-clipboard (Wayland)"},
    {"File management","Copy Paths (X11)","Copy selected Linux paths to the X11 clipboard.",
     "set -- %F; [ \"$#\" -gt 0 ] || exit 1; printf '%%s\\n' \"$@\" | xclip -selection clipboard","xclip","xclip (X11)"},
    {"File management","Command Centre","Open a terminal in the source drawer.",
     "x-terminal-emulator --working-directory=%d","x-terminal-emulator","a terminal providing x-terminal-emulator"},
    {"File management","Open Opposite","Open the selected drawer in the opposite lister.","dopen:openopposite","","Built-in"},
    {"File management","Open With","Choose an application for the selected file.","dopen:openwith","","Built-in"},
    {"File management","File Information","Inspect the selection using the built-in information action.","dopen:info","","Built-in"},
    {"File management","Smart Compare","Compare source and destination using the built-in comparison.","dopen:compare","","Built-in"},
    {"File management","Find Duplicates","Report duplicate files below the source drawer; does not remove them.",
     "jdupes -r %d | zenity --text-info --title='Duplicate files' --width=720 --height=440","jdupes zenity","jdupes, zenity"},
    {"File management","Folder Tree","Display a recursive directory tree.",
     "tree -a %d | zenity --text-info --title='Folder tree' --width=720 --height=440","tree zenity","tree, zenity"},
    {"File management","File Types","Report the type of each selected item.",
     "set -- %F; [ \"$#\" -gt 0 ] || exit 1; file -- \"$@\" | zenity --text-info --title='File types' --width=720 --height=400","file zenity","file, zenity"},
    {"Amiga tools","Open Amiberry","Launch the selected local configuration or file with Amiberry.",
     "f=%f; [ -n \"$f\" ] && amiberry --autoload \"$f\"","amiberry","Amiberry"},
    {"Amiga tools","Protect","Edit Amiga protection attributes through the built-in action.","dopen:protect","","Built-in"},
    {"Amiga tools","ToolTypes","Edit the selected Amiga icon ToolTypes.","dopen:tooltypes","","Built-in"},
    {"Amiga tools","Icon Information","Inspect Amiga icon information.","dopen:iconinfo","","Built-in"},
    {"Amiga tools","Show Companion Files","Report whether the selected file has its .info and .uaem companions.",
     "f=%f; [ -n \"$f\" ] || exit 1; { printf 'Main: %%s\\n' \"$f\"; for ext in info uaem; do if [ -e \"$f.$ext\" ]; then printf 'Present: %%s\\n' \"$f.$ext\"; else printf 'Missing: .%%s\\n' \"$ext\"; fi; done; } | zenity --text-info --title='Amiga companions' --width=680 --height=300","zenity","zenity"},
    {"Amiga tools","UAEM Orphan Report","List metadata files whose main file is missing; no files are deleted.",
     "find %d -type f -name '*.uaem' -exec sh -c 'for m do [ -e \"${m%.uaem}\" ] || printf \"%%s\\n\" \"$m\"; done' sh {} + | zenity --text-info --title='UAEM orphan report' --width=720 --height=440","find zenity","findutils, zenity"},
    {"Amiga tools","INFO Orphan Report","List .info files without a corresponding main file (some may be legitimate).",
     "find %d -type f -name '*.info' -exec sh -c 'for m do [ -e \"${m%.info}\" ] || printf \"%%s\\n\" \"$m\"; done' sh {} + | zenity --text-info --title='INFO orphan report' --width=720 --height=440","find zenity","findutils, zenity"},
    {"Archives","Archive Actions","Open the built-in archive operations menu.","dopen:archive","","Built-in"},
    {"Archives","Create ZIP","Use the built-in ZIP creation workflow.","dopen:makezip","","Built-in"},
    {"Archives","Create LHA","Use the built-in LHA creation workflow.","dopen:makelha","","Built-in; LHA support required"},
    {"Archives","List Archive","List the contents of the selected archive.","dopen:listarc","","Built-in"},
    {"Archives","Test Archive","Check the selected archive using the built-in archive action.","dopen:testarc","","Built-in"},
    {"Archives","Extract to Destination","Extract using the built-in workflow and prompts.","dopen:extract","","Built-in"},
    {"Audio & video","Convert to FLAC","Convert selected local media to a FLAC subfolder; never overwrite existing output.",
     "set -- %F; [ \"$#\" -gt 0 ] || exit 1; mkdir -p %d/FLAC || exit 1; for f do ffmpeg -hide_banner -loglevel error -n -i \"$f\" -vn %d/FLAC/\"$(basename \"${f%.*}\").flac\" || exit 1; done","ffmpeg","ffmpeg"},
    {"Audio & video","Convert to MP3","Convert selected local media to an MP3 subfolder; never overwrite existing output.",
     "set -- %F; [ \"$#\" -gt 0 ] || exit 1; mkdir -p %d/MP3 || exit 1; for f do ffmpeg -hide_banner -loglevel error -n -i \"$f\" -vn -q:a 2 %d/MP3/\"$(basename \"${f%.*}\").mp3\" || exit 1; done","ffmpeg","ffmpeg"},
    {"Audio & video","Media Report","Display technical media information for selected local files.",
     "set -- %F; [ \"$#\" -gt 0 ] || exit 1; for f do printf '\\n--- %%s ---\\n' \"$f\"; mediainfo \"$f\"; done | zenity --text-info --title='Media report' --width=720 --height=440","mediainfo zenity","mediainfo, zenity"},
    {"Audio & video","Play","Open selected media using the built-in play action.","dopen:play","","Built-in"},
    {"Images","Image Actions","Open the built-in image tools.","dopen:image","","Built-in"},
    {"Images","Show Image","Open the selected image using the built-in view action.","dopen:show","","Built-in"},
    {"Images","Image Metadata","Display metadata without modifying the selected images.",
     "set -- %F; [ \"$#\" -gt 0 ] || exit 1; exiftool -- \"$@\" | zenity --text-info --title='Image metadata' --width=720 --height=440","exiftool zenity","libimage-exiftool-perl, zenity"},
    {"Images","Contact Sheet","Create a uniquely named JPEG contact sheet of the selected local images.",
     "set -- %F; [ \"$#\" -gt 0 ] || exit 1; out=$(mktemp %d/contact-sheet-XXXXXX.jpg) || exit 1; montage \"$@\" -thumbnail '240x180>' -geometry '240x180+8+8' -tile 4x \"$out\" && xdg-open \"$out\"","montage xdg-open","imagemagick, xdg-utils"},
    {"Images","Make GIF","Create a uniquely named animated GIF from selected local images.",
     "set -- %F; [ \"$#\" -gt 0 ] || exit 1; out=$(mktemp %d/animation-XXXXXX.gif) || exit 1; convert -delay 12 -loop 0 \"$@\" -resize '1280x720>' \"$out\" && xdg-open \"$out\"","convert xdg-open","imagemagick, xdg-utils"},
    {"Maintenance","Create SHA256","Write a checksum manifest for the selected local file. Refuses to overwrite an existing manifest.",
     "f=%f; [ -f \"$f\" ] || exit 1; dir=$(dirname -- \"$f\"); base=$(basename -- \"$f\"); out=\"$dir/${base%.*}-SHA.txt\"; (set -C; cd -- \"$dir\" && sha256sum -- \"$base\" > \"$out\")","sha256sum","coreutils"},
    {"Maintenance","Verify SHA256","Check files against a selected checksum manifest and display the result.",
     "f=%f; [ -f \"$f\" ] || exit 1; dir=$(dirname -- \"$f\"); base=$(basename -- \"$f\"); tmp=$(mktemp) || exit 1; trap 'rm -f -- \"$tmp\"' EXIT; (cd -- \"$dir\" && sha256sum -c -- \"$base\") > \"$tmp\" 2>&1; rc=$?; zenity --text-info --title='SHA256 verification' --filename=\"$tmp\" --width=700 --height=400; exit \"$rc\"","sha256sum zenity","coreutils, zenity"},
    {"Maintenance","Sync Preview","Preview source-to-destination differences without copying or deleting files.","dopen:syncpreview","rsync","rsync"},
    {"Maintenance","Checksum","Use the built-in checksum action.","dopen:checksum","","Built-in"},
    {"Maintenance","Get Sizes","Calculate sizes of selected drawers using the built-in action.","dopen:getsizes","","Built-in"},
    {"Maintenance","Disk Space","Show available and used space for the source drawer.",
     "df -h -- %d | zenity --text-info --title='Disk space' --width=620 --height=280","df zenity","coreutils, zenity"},
    {"Maintenance","Undo","Invoke Directory Open's supported file-operation Undo; does not undo external scripts.","dopen:undo","","Built-in"},
};
#define RECIPE_COUNT G_N_ELEMENTS(script_recipes)

static inline char *recipe_missing(const ScriptRecipe *recipe)
{
    g_auto(GStrv) programs=g_strsplit(recipe->programs," ",-1);
    GString *missing=g_string_new(NULL);
    for(guint i=0;programs[i];i++) {
        if(!*programs[i])continue;
        g_autofree char *path=g_find_program_in_path(programs[i]);
        if(!path) {
            if(missing->len)g_string_append(missing,", ");
            g_string_append(missing,programs[i]);
        }
    }
    return g_string_free(missing,FALSE);
}
