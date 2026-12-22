"""
kit.py — typed bases for CyberSlate apps.

slate.py is the toolkit (draw anything, every primitive). kit.py is the shapes an app usually is: a class to
subclass, its attributes saying what the app is, a few methods to override for what it does. The base carries the
slate's rules (Back, the highlight's shape, what ends a call, what is kept on disk), so an app written by an agent
gets them right by not writing them. The stock apps use these bases and serve as examples.

    class Moon(kit.App):            # an app: what it is, as attributes
        id = "moon"                 # its folder's name (and its data folder's)
        home = Home                 # its first screen's class
        # sleep = Face              # a sleep face (a Screen class)      sleep_sync, sync, inbox: functions, as slate.App's
    app = Moon()

    kit.ListScreen    rows under headings, scrolled (Journal's list)        kit.SheetScreen  a card over what was in front
    kit.Player        a recording's player, a part of a screen               kit.Confirm      blurred delete confirmation card
    kit.FormScreen    a title, the app's rows, notes: one editor that moves (the To-do's item, Calendar's event)
    kit.KitScreen     what they share: back(), tap(hot, e), other(e)

    class Interview(kit.CallScreen):   # a voice call with Claude, as a screen (Debate's is this)
        title = "Job interview"
        instructions = "You are a fair hiring manager…"
        opening = "(The interview starts now. Greet them and ask your first question.)"
        buttons = [("Hint", "(Hint)", "You asked for a hint")]
"""
import slate
from slate import (
    BLACK, BOLD, CENTRE, DARK, DH, DW, GRAY, HEADER_H, HOT_BACK, LEFT, LIGHT,
    MARGIN, RD_FAST, RIGHT, SANS, SEMI, WHITE, Draw, Ev, Screen,
)
from kit_screens import (
    CallButton, App, KitScreen, SHEET_X, SHEET_Y, SHEET_W, SHEET_H, trash_icon, TRASH_W, TRASH_H,
    trash_button, CLEAR_R, HOT_CLEAR, clear_x, CONFIRM_W, CONFIRM_H, HOT_CONFIRM_YES,
    HOT_CONFIRM_NO, Confirm, SheetScreen, LIST_Y, HOT_ROW0, ListScreen, F_TITLE, F_NOTES,
    one_spaced, FormScreen,
)
from kit_settings import (
    _Field, _Choice, _Model, _Voice, _Switch, _Value, _Date, _Number, _Text, Choice, ModelPick,
    NO_VOICE, VoicePick, Switch, Value, Date, Number, Text, Settings,
)
from kit_audio import (
    HOT_PLAY, HOT_SCRUB, HOT_PPREV, HOT_PBACK, HOT_PFWD, HOT_PNEXT, HOT_PSLOWER, HOT_PFASTER,
    TRACK_X0, TRACK_X1, Player, clock, CALL_SPEEDS, STATE_WORD, CALL_STATE, HOT_CALL, HOT_SLOWER,
    HOT_FASTER, HOT_BTN0, LINE_PT, BUB_PX, BUB_PY, TAIL_H, GAP, ROW_Y, BTN_H, CallScreen,
    HOT_ART_TTS_MORE, HOT_ART_SLOWER, HOT_ART_FASTER, HOT_ART_VOICE, HOT_ART_CARD, TTS_S,
    TTS_CARET, SP_W, SP_H, SP_PILL_W, voice_card, voice_card_tap, last_lines, DOCK_BOT, DOCK_R2_H,
    DOCK_R2_Y, DOCK_GAP, DOCK_R1_H, DOCK_R1_Y, DOCK_TOP, DOCK_W, DOCK_BGAP, DOCK_A_L, DOCK_A_R, SB_DOCK_H,
    DOCK_C_L, DOCK_C_R, HOT_DOCK_CONT, HOT_DOCK_ACTION, HOT_DOCK_INTERRUPT, VoiceDock,
    split_live_partial, live_text_lines, draw_live_text,
)
from kit_reader import (
    HOT_ART_PREV, HOT_ART_NEXT, HOT_ART_AA, HOT_ART_ASK, HOT_ART_LISTEN, HOT_ART_PAGE,
    HOT_ART_GOTO, HOT_ART_LINK0, HOT_ART_SHEET, HOT_ART_SIZE, HOT_ART_BOLD, HOT_ART_FONT0,
    HOT_ART_SPACING0, HOT_ART_MARGIN0, HOT_ART_ALIGN0, ART_SIZES, ART_MARGINS, ART_X, ART_W,
    ART_BAR_Y, ART_TITLE_Y, ART_TOP, ART_FOOT, ART_SHEET_ROW, ART_SHEET_Y, _READER_FILE, ReadState,
    ReaderType, TYPE_DEFAULT, _reader, _reader_save, reader_type, type_style, keep_links, _plain,
    _SENT_END, _NOT_END, sentences, ArticleScreen, Contents, GoToPage, ask_about, LibraryPost,
    HOT_LIB_REFRESH, LIB_WIFI_WAIT, _MONTHS, date_label, Library,
)
