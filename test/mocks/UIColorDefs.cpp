// UIColor's members are defined by each display driver (e.g. SH1106Display.cpp).
// The native env builds no driver, and links the UI code into every test, so the
// monochrome palette is defined once here.
#include <helpers/ui/DisplayDriver.h>

ColorVal UIColor::window_bkg = 0;
ColorVal UIColor::title_bkg = 0;
ColorVal UIColor::title_txt = 1;
ColorVal UIColor::primary_txt = 1;
ColorVal UIColor::secondary_txt = 1;
ColorVal UIColor::warning_txt = 1;
ColorVal UIColor::popup_bkg = 0;
ColorVal UIColor::popup_txt = 1;
ColorVal UIColor::corp_blue = 1;
