SET(SOURCES components/ui_comp_wifibutton.c
    components/ui_comp_wifibutton1.c
    components/ui_comp.c
    screens/ui_Screen1.c
    screens/ui_Screen2.c
    screens/ui_settingScreen.c
    ui.c
    components/ui_comp_hook.c
    ui_helpers.c
    ui_events.c
    images/ui_img_beijing_png.c
    images/ui_img_2078272278.c
    images/ui_img_notes_png.c
    images/ui_img_1757177593.c
    images/ui_img_1136103459.c
    images/ui_img_computer_png.c
    images/ui_img_waiting_png.c
    images/ui_img_filter_png.c
    images/ui_img_drink_remind_png.c
    fonts/ui_font_Font1.c
    fonts/ui_font_Font2.c
    fonts/ui_font_Font3.c
    fonts/ui_font_Font30.c
    fonts/ui_font_time1.c
    fonts/ui_font_time2.c)

add_library(ui ${SOURCES})
