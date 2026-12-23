// platform/sysclk_client.h - whether sys-clk sets this title's clocks now (sysclk_client.cpp).
#pragma once

namespace bar::nx {

struct SysClk { bool cpu = false, gpu = false; };
void sysclk_connect();      // looks whether it is running; again later when it was not
SysClk sysclk_ask();

}
