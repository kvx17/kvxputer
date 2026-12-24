#include "pda_edit_screen.h"

#include "i18n.h"
#include "asset_manager.h"
#include "clipboard.h"
#include "favorites_actions.h"
#include "kvx_style.h"
#include "linux_input.h"
#include "pda_lib.h"
#include "theme.h"
#include "ui_const.h"
#include "vault_lib.h"

#include <vector>

namespace screen {

PdaEditScreen::PdaEditScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : KvxScreen(view_model, assets) {
    multiline_ = view_model.model().pda_multiline();
    initial_text_ = view_model.model().work_input();
    const auto mode = view_model.model().pda_edit_mode();
    switch (mode) {
    case model::PdaEditMode::PromptDate:
        title_ = tr("Date YYYYMMDD");
        break;
    case model::PdaEditMode::PromptTime:
        title_ = tr("Time HHMM");
        break;
    case model::PdaEditMode::PromptFilter:
        title_ = tr("Filter");
        break;
    case model::PdaEditMode::PromptDue:
        title_ = tr("Due YYYY-MM-DD");
        break;
    case model::PdaEditMode::PromptField: {
        const int f = view_model.model().pda_edit_field();
        if (view_model.model().pda_kind() == model::PdaKind::Contacts) {
            title_ = f == 0 ? trc("person", "Name") : (f == 1 ? tr("Phone") : tr("Address"));
        } else {
            title_ = tr("Edit");
        }
        break;
    }
    default:
        switch (view_model.model().pda_kind()) {
        case model::PdaKind::Notes:
            title_ = tr("Note");
            break;
        case model::PdaKind::Memos:
            title_ = tr("Memo");
            break;
        case model::PdaKind::Todo:
            title_ = tr("Task");
            break;
        case model::PdaKind::Alarms:
            title_ = tr("Label");
            break;
        default:
            title_ = tr("Edit");
            break;
        }
        break;
    }
    // Calendar wizard: the step is encoded in work_output ("__cal__time|title|...").
    {
        const auto& m = view_model.model();
        const std::string& wo = m.work_output();
        if (mode == model::PdaEditMode::PromptTime &&
            (m.pda_path() == "__calendar__" || m.pda_path() == "__cal_edit__")) {
            title_ = tr("Event time (HHMM)");
        }
        if (wo.rfind("__cal__", 0) == 0) {
            const std::string body = wo.substr(7);
            int pipes = 0;
            for (char ch : body)
                if (ch == '|') ++pipes;
            title_ = pipes == 0 ? tr("Event title")
                                : (pipes == 1 ? tr("Duration (optional, e.g. 1h)") : tr("Location (optional)"));
        }
    }
    init();
}

void PdaEditScreen::build() {
    make_header(content(), title_.c_str());
    const auto tok = tokens();
    const lv_font_t* font = assets().load_standard_font(14);
    if (!font) font = KVX_FONT(14);

    if (!multiline_) {
        input_ta_ = view::make_line_input(content(), tok, font, view::kScreenWidth - ui::px(8));
        lv_textarea_set_text(input_ta_, view_model().work_input().c_str());
        lv_obj_align(input_ta_, LV_ALIGN_TOP_MID, 0, ui::px(24));
        return;
    }

    input_ta_ = lv_textarea_create(content());
    lv_obj_set_size(input_ta_, view::kScreenWidth - ui::px(8), view::kContentHeight - ui::px(22));
    lv_obj_align(input_ta_, LV_ALIGN_TOP_MID, 0, ui::px(20));
    lv_textarea_set_text(input_ta_, view_model().work_input().c_str());
    lv_obj_set_style_pad_all(input_ta_, ui::px(4), LV_PART_MAIN);
    lv_obj_set_style_bg_color(input_ta_, tok.surface, 0);
    lv_obj_set_style_bg_opa(input_ta_, LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(input_ta_, tok.ink, 0);
    lv_obj_set_style_border_color(input_ta_, tok.main, 0);
    lv_obj_set_style_border_width(input_ta_, ui::px(1), 0);
    lv_obj_set_style_outline_width(input_ta_, 0, LV_PART_MAIN);
    lv_obj_set_style_text_font(input_ta_, font, 0);
    lv_obj_add_state(input_ta_, LV_STATE_FOCUSED);
}

const char* PdaEditScreen::typing_hint() const {
    // i18n: max 264 px at 11
    return multiline_ ? tr("Type 6=Save Tab=Menu Esc=Cancel") : tr("Type Enter=OK Tab=Menu Esc=Cancel");
}

bool PdaEditScreen::commit_notes() {
    std::string path = view_model().model().pda_path();
    const std::string body = lv_textarea_get_text(input_ta_);
    std::string error;
    if (!tools::pda::save_note(path, body, error)) return false;
    view_model().model().set_pda_path(path);
    return true;
}

bool PdaEditScreen::commit_memos() {
    std::vector<std::string> lines;
    std::string error;
    tools::pda::load_memos(lines, error);
    const std::string text = tools::pda::strip_pipes(lv_textarea_get_text(input_ta_));
    if (text.empty()) return false;
    if (view_model().model().pda_edit_mode() == model::PdaEditMode::Edit) {
        const int idx = view_model().model().pda_item_index();
        if (idx >= 0 && idx < static_cast<int>(lines.size())) lines[static_cast<size_t>(idx)] = text;
        else lines.push_back(text);
    } else {
        lines.push_back(text);
    }
    return tools::pda::save_memos(lines, error);
}

bool PdaEditScreen::commit_todo() {
    std::vector<tools::pda::Task> tasks;
    std::string error;
    tools::pda::load_tasks(tasks, error);
    const std::string text = tools::pda::strip_pipes(lv_textarea_get_text(input_ta_));
    if (text.empty()) return false;
    if (view_model().model().pda_edit_mode() == model::PdaEditMode::Edit) {
        const int idx = view_model().model().pda_item_index();
        if (idx >= 0 && idx < static_cast<int>(tasks.size())) {
            tasks[static_cast<size_t>(idx)].text = text;
        } else {
            tools::pda::Task t;
            t.text = text;
            tasks.push_back(t);
        }
    } else {
        tools::pda::Task t;
        t.text = text;
        tasks.push_back(t);
    }
    tools::pda::sort_tasks(tasks);
    return tools::pda::save_tasks(tasks, error);
}

bool PdaEditScreen::commit_contacts_field() {
    auto& model = view_model().model();
    const std::string text = tools::pda::strip_pipes(lv_textarea_get_text(input_ta_));
    const int field = model.pda_edit_field();
    // Stash fields in work_output as name|phone|address progressively
    std::string stash = model.work_output();
    if (stash.rfind("__contact__", 0) != 0) stash = "__contact__||";
    // parse after marker
    std::string payload = stash.substr(11); // after __contact__
    std::string parts[3] = {"", "", ""};
    size_t start = 0;
    for (int i = 0; i < 3; ++i) {
        const auto p = payload.find('|', start);
        if (p == std::string::npos) {
            parts[i] = payload.substr(start);
            break;
        }
        parts[i] = payload.substr(start, p - start);
        start = p + 1;
    }
    parts[field] = text;
    if (field == 0 && text.empty()) return false;

    if (field < 2) {
        model.set_work_output(std::string("__contact__") + parts[0] + "|" + parts[1] + "|" + parts[2]);
        model.set_pda_edit_field(field + 1);
        model.set_work_input("");
        view_model().open_pda_edit(model::PdaEditMode::PromptField, false);
        return true; // stay in edit flow
    }

    std::vector<tools::pda::Contact> contacts;
    std::string error;
    tools::pda::load_contacts(contacts, error);
    tools::pda::Contact c;
    c.name = parts[0];
    c.phone = parts[1];
    c.address = parts[2];
    const int idx = model.pda_item_index();
    if (model.pda_edit_mode() == model::PdaEditMode::Edit ||
        (idx >= 0 && idx < static_cast<int>(contacts.size()) && model.work_output().rfind("__contact__", 0) == 0 &&
         !contacts.empty() && model.pda_path() == "__edit_contact__")) {
        if (idx >= 0 && idx < static_cast<int>(contacts.size())) contacts[static_cast<size_t>(idx)] = c;
        else contacts.push_back(c);
    } else if (model.pda_path() == "__edit_contact__" && idx >= 0 && idx < static_cast<int>(contacts.size())) {
        contacts[static_cast<size_t>(idx)] = c;
    } else {
        contacts.push_back(c);
    }
    tools::pda::save_contacts(contacts, error);
    model.set_work_output("");
    model.set_pda_path("");
    view_model().open_pda_list(model::PdaKind::Contacts);
    return true;
}

bool PdaEditScreen::commit_alarm_step() {
    auto& model = view_model().model();
    const auto mode = model.pda_edit_mode();
    const std::string text = lv_textarea_get_text(input_ta_);

    if (mode == model::PdaEditMode::PromptDate) {
        int y, m, d;
        if (!tools::pda::parse_yyyymmdd(text, y, m, d)) return false;
        model.set_cal_date(y, m, d);
        const auto now = tools::pda::local_now();
        char buf[8];
        std::snprintf(buf, sizeof(buf), "%02d%02d", now.tm_hour, now.tm_min);
        model.set_work_input(buf);
        view_model().open_pda_edit(model::PdaEditMode::PromptTime, false);
        return true;
    }
    if (mode == model::PdaEditMode::PromptTime) {
        int h, mi;
        if (!tools::pda::parse_hhmm(text, h, mi)) return false;
        // stash time in work_output
        model.set_work_output(tools::pda::format_time(h, mi));
        model.set_work_input("");
        view_model().open_pda_edit(model::PdaEditMode::New, false); // label
        // Keep kind Alarms; title becomes Label via constructor on next screen
        return true;
    }
    // Label commit
    std::vector<tools::pda::Alarm> alarms;
    std::string error;
    tools::pda::load_alarms(alarms, error);
    if (mode == model::PdaEditMode::Edit) {
        const int idx = model.pda_item_index();
        if (idx >= 0 && idx < static_cast<int>(alarms.size())) {
            alarms[static_cast<size_t>(idx)].label = tools::pda::strip_pipes(text);
            tools::pda::save_alarms(alarms, error);
        }
        view_model().open_pda_list(model::PdaKind::Alarms);
        return true;
    }
    tools::pda::Alarm a;
    a.triggered = false;
    a.year = model.cal_year();
    a.month = model.cal_month();
    a.day = model.cal_day();
    int h = 0, mi = 0;
    tools::pda::parse_time(model.work_output(), h, mi);
    a.hour = h;
    a.minute = mi;
    a.label = tools::pda::strip_pipes(text);
    alarms.push_back(a);
    tools::pda::save_alarms(alarms, error);
    model.set_work_output("");
    view_model().open_pda_list(model::PdaKind::Alarms);
    return true;
}

bool PdaEditScreen::commit_filter() {
    // Store filter in work_output; list will read... actually list uses local filter_.
    // Use model work_output as filter stash.
    view_model().model().set_work_output(std::string("__filter__") + lv_textarea_get_text(input_ta_));
    view_model().open_pda_list(model::PdaKind::Contacts);
    return true;
}

bool PdaEditScreen::commit_due() {
    std::vector<tools::pda::Task> tasks;
    std::string error;
    tools::pda::load_tasks(tasks, error);
    const int idx = view_model().model().pda_item_index();
    if (idx < 0 || idx >= static_cast<int>(tasks.size())) return false;
    tasks[static_cast<size_t>(idx)].due = tools::pda::strip_pipes(lv_textarea_get_text(input_ta_));
    tools::pda::sort_tasks(tasks);
    tools::pda::save_tasks(tasks, error);
    view_model().open_pda_list(model::PdaKind::Todo);
    return true;
}

bool PdaEditScreen::commit_calendar_event() {
    auto& model = view_model().model();
    const bool editing = model.pda_path() == "__cal_edit__";
    const int idx = model.pda_item_index();

    // Prefill helper: when editing, the next step shows the existing field.
    auto edit_field = [&](int step) -> std::string {
        if (!editing) return "";
        std::vector<tools::pda::Event> ev;
        std::string err;
        tools::pda::load_events(ev, err);
        if (idx < 0 || idx >= static_cast<int>(ev.size())) return "";
        switch (step) {
        case 1: return ev[static_cast<size_t>(idx)].title;
        case 2: return ev[static_cast<size_t>(idx)].duration;
        case 3: return ev[static_cast<size_t>(idx)].location;
        default: return "";
        }
    };
    auto to_step = [&](const std::string& body, const std::string& prefill) {
        model.set_work_output("__cal__" + body);
        model.set_work_input(prefill);
        model.set_pda_edit_mode(model::PdaEditMode::New);
        model.set_pda_multiline(false);
        view_model().show_page(model::AppPage::PdaEdit);
    };

    // Step 0: time -> start the field body.
    if (model.pda_edit_mode() == model::PdaEditMode::PromptTime) {
        int h, mi;
        if (!tools::pda::parse_hhmm(lv_textarea_get_text(input_ta_), h, mi)) return false;
        to_step(tools::pda::format_time(h, mi), edit_field(1));  // -> title
        return true;
    }

    // Steps 1-3: title, duration, location. Accumulate in work_output body.
    std::string body = model.work_output();
    body = body.rfind("__cal__", 0) == 0 ? body.substr(7) : std::string();
    const std::string input = tools::pda::strip_pipes(lv_textarea_get_text(input_ta_));
    int pipes = 0;
    for (char ch : body)
        if (ch == '|') ++pipes;
    if (pipes == 0 && input.empty()) return false;  // title is required
    body += "|" + input;
    const int filled = pipes + 1;  // fields added after the time
    if (filled < 3) {              // still need duration / location
        to_step(body, edit_field(filled + 1));
        return true;
    }

    // body == time|title|duration|location
    std::string parts[4];
    size_t start = 0;
    for (int i = 0; i < 3; ++i) {
        const auto p = body.find('|', start);
        parts[i] = body.substr(start, p - start);
        start = (p == std::string::npos) ? body.size() : p + 1;
    }
    parts[3] = body.substr(start);

    std::vector<tools::pda::Event> events;
    std::string error;
    tools::pda::load_events(events, error);
    if (editing && idx >= 0 && idx < static_cast<int>(events.size())) {
        auto& e = events[static_cast<size_t>(idx)];
        e.time = parts[0];
        e.title = parts[1];
        e.duration = parts[2];
        e.location = parts[3];
    } else {
        tools::pda::Event e;
        e.date = tools::pda::format_date(model.cal_year(), model.cal_month(), model.cal_day());
        e.time = parts[0];
        e.title = parts[1];
        e.duration = parts[2];
        e.location = parts[3];
        events.push_back(e);
    }
    tools::pda::save_events(events, error);
    model.set_work_output("");
    model.set_pda_path("");
    view_model().open_pda_day();
    return true;
}

void PdaEditScreen::commit() {
    auto& model = view_model().model();
    view_model().set_work_input(lv_textarea_get_text(input_ta_));

    // Calendar wizard: the "__cal__" marker carries later steps; the first (time)
    // step is recognised by the calendar path.
    if (model.work_output().rfind("__cal__", 0) == 0 ||
        (model.pda_edit_mode() == model::PdaEditMode::PromptTime &&
         (model.pda_path() == "__calendar__" || model.pda_path() == "__cal_edit__"))) {
        commit_calendar_event();
        return;
    }

    switch (model.pda_edit_mode()) {
    case model::PdaEditMode::PromptFilter:
        commit_filter();
        return;
    case model::PdaEditMode::PromptDue:
        commit_due();
        return;
    case model::PdaEditMode::PromptField:
        commit_contacts_field();
        return;
    case model::PdaEditMode::PromptDate:
    case model::PdaEditMode::PromptTime:
        if (model.pda_path() == "__calendar__" || model.pda_path() == "__cal_edit__") {
            commit_calendar_event();
            return;
        }
        commit_alarm_step();
        return;
    default:
        break;
    }

    switch (model.pda_kind()) {
    case model::PdaKind::Notes:
        if (commit_notes()) view_model().open_pda_list(model::PdaKind::Notes);
        break;
    case model::PdaKind::Memos:
        if (commit_memos()) view_model().open_pda_list(model::PdaKind::Memos);
        break;
    case model::PdaKind::Todo:
        if (commit_todo()) view_model().open_pda_list(model::PdaKind::Todo);
        break;
    case model::PdaKind::Alarms:
        commit_alarm_step();
        break;
    case model::PdaKind::Contacts:
        commit_contacts_field();
        break;
    }
}

bool PdaEditScreen::handle_key(uint32_t key) {
    if (key == LV_KEY_ESC) {
        if (tools::vault::notes_mode() && view_model().model().pda_kind() == model::PdaKind::Notes &&
            input_ta_) {
            const char* text = lv_textarea_get_text(input_ta_);
            const std::string body = text ? text : "";
            if (body != initial_text_) {
                std::vector<view::widgets::ContextAction> acts;
                acts.push_back({tr("Save"), view::ICON_CHECK, [this]() {
                                    if (commit_notes()) view_model().open_pda_list(model::PdaKind::Notes);
                                }});
                acts.push_back({tr("Discard"), view::ICON_MINUS,
                                [this]() { view_model().open_pda_list(model::PdaKind::Notes); }, true});
                open_context_menu(tr("Save changes?"), std::move(acts));
                return true;
            }
            view_model().open_pda_list(model::PdaKind::Notes);
            return true;
        }
        view_model().go_back();
        return true;
    }
    // Tab opens the shared edit context menu (copy / cut / paste / clear).
    if (key == platform::kKeyTab && input_ta_) {
        std::vector<view::widgets::ContextAction> acts;
        acts.push_back({tr("Copy all"), nullptr, [this]() {
                            tools::clipboard_set(lv_textarea_get_text(input_ta_));
                        }});
        acts.push_back({tr("Cut all"), nullptr,
                        [this]() {
                            tools::clipboard_set(lv_textarea_get_text(input_ta_));
                            lv_textarea_set_text(input_ta_, "");
                        },
                        true});
        acts.push_back({tr("Paste"), nullptr,
                        [this]() { lv_textarea_add_text(input_ta_, tools::clipboard_get().c_str()); },
                        false, tools::clipboard_has()});
        acts.push_back({tr("Clear"), nullptr, [this]() { lv_textarea_set_text(input_ta_, ""); }, true});
        acts.push_back(view::favorite_context_action(view_model(), "page:pda"));
        open_context_menu(tr("Edit"), std::move(acts));
        return true;
    }
    if (!multiline_ && (key == LV_KEY_ENTER || key == '\n')) {
        commit();
        return true;
    }
    // Multiline: key 6 / Controlless 'save' via ActionBar; also Ctrl not available — use F5-like: key == 6 ASCII?
    // ActionBar slot 2 handles save. Enter inserts newline via textarea default if we don't consume.
    if (multiline_ && key == LV_KEY_ENTER) {
        return false; // let default typing path... but we are in handle_key for screen keys
    }
    // Printable characters go to textarea
    if (key >= 32 && key < 127) {
        lv_textarea_add_char(input_ta_, key);
        return true;
    }
    if (key == LV_KEY_BACKSPACE || key == 8) {
        lv_textarea_delete_char(input_ta_);
        return true;
    }
    if (key == LV_KEY_DEL || key == 127) {
        lv_textarea_delete_char_forward(input_ta_);
        return true;
    }
    if (key == LV_KEY_LEFT) {
        lv_textarea_cursor_left(input_ta_);
        return true;
    }
    if (key == LV_KEY_RIGHT) {
        lv_textarea_cursor_right(input_ta_);
        return true;
    }
    if (key == LV_KEY_UP) {
        lv_textarea_cursor_up(input_ta_);
        return true;
    }
    if (key == LV_KEY_DOWN) {
        lv_textarea_cursor_down(input_ta_);
        return true;
    }
    if (multiline_ && (key == LV_KEY_ENTER || key == '\n')) {
        lv_textarea_add_char(input_ta_, '\n');
        return true;
    }
    return KvxScreen::handle_key(key);
}

std::array<view::widgets::ActionSlot, 5> PdaEditScreen::nav_actions() {
    return {{
        {view::ICON_ARROW_BACK, [this]() { handle_key(LV_KEY_ESC); }},
        {},
        {view::ICON_CHECK, [this]() { commit(); }},
        {},
        {view::ICON_HOUSE, [this]() {
             if (tools::vault::notes_mode()) {
                 tools::vault::set_notes_mode(false);
                 tools::vault::lock();
             }
             view_model().go_home();
         }},
    }};
}

} // namespace screen
