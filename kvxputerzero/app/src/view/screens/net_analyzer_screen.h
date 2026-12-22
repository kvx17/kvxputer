#pragma once

#include "kvx_screen.h"
#include "net_instrument.h"
#include "tab_strip.h"

#include <memory>

namespace screen {

// Wired Network Analyzer under Ethernet. Hosts NetInstrument on pick_eth_iface()
// with the original eight-tab strip (STAT/DHCP/VLAN/PING/NET/ARP/PORT/LOG).
class NetAnalyzerScreen final : public KvxScreen {
public:
    NetAnalyzerScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    ~NetAnalyzerScreen() override;

protected:
    void build() override;
    bool handle_key(uint32_t key) override;
    std::array<view::widgets::ActionSlot, 5> nav_actions() override;
    const char* typing_hint() const override;

private:
    void move_strip(int delta);
    void sync_strip();

    std::unique_ptr<NetInstrument> inst_;
    std::unique_ptr<view::widgets::TabStrip> strip_;
    lv_obj_t* chip_{nullptr};
    lv_obj_t* body_{nullptr};
};

} // namespace screen
