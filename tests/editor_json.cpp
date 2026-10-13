// Everything the editor page reads from the plugin must parse as JSON, under a decimal-comma locale
// too: the parameter list, the preset list, and the poll (values, preset, meters) after loading each
// factory preset and playing a note through it.
#include <clap/clap.h>

#include <clocale>
#include <cstdio>
#include <string>
#include <vector>

#include "choc/text/choc_JSON.h"
#include "entry_impl.hpp"
#include "gui/editor.hpp"

namespace {
const clap_host kHost{CLAP_VERSION_INIT, nullptr, "test", "", "", "0",
                      [](const clap_host*, const char*) -> const void* { return nullptr; },
                      [](const clap_host*) {}, [](const clap_host*) {}, [](const clap_host*) {}};

int failures = 0;

// the plugin writes under the test's locale; choc reads numbers with strtod, so it reads under "C"
choc::value::Value parse(const char* what, const std::string& json) {
    std::string locale = std::setlocale(LC_NUMERIC, nullptr);
    std::setlocale(LC_NUMERIC, "C");
    choc::value::Value v;
    try {
        v = choc::json::parse(json);
    } catch (const std::exception& e) {
        if (failures++ < 8) std::printf("%s: %s\n  %.300s\n", what, e.what(), json.c_str());
    }
    std::setlocale(LC_NUMERIC, locale.c_str());
    return v;
}

// one block with a note held, so the meters carry real numbers
void play(const clap_plugin* p) {
    constexpr uint32_t kFrames = 512;
    std::vector<float> l(kFrames), r(kFrames);
    float* chans[2] = {l.data(), r.data()};
    clap_audio_buffer out{};
    out.data32 = chans;
    out.channel_count = 2;
    clap_event_note on{};
    on.header = {sizeof on, 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_NOTE_ON, 0};
    on.note_id = -1, on.port_index = 0, on.channel = 0, on.key = 60, on.velocity = 0.9;
    clap_input_events in{&on, [](const clap_input_events*) { return uint32_t(1); },
                         [](const clap_input_events* list, uint32_t) {
                             return &static_cast<const clap_event_note*>(list->ctx)->header;
                         }};
    clap_output_events outEvents{nullptr, [](const clap_output_events*, const clap_event_header*) { return true; }};
    clap_process proc{};
    proc.steady_time = -1;
    proc.frames_count = kFrames;
    proc.audio_outputs = &out;
    proc.audio_outputs_count = 1;
    proc.in_events = &in;
    proc.out_events = &outEvents;
    p->process(p, &proc);
}

void run(const char* locale) {
    std::setlocale(LC_NUMERIC, locale);
    char half[16];
    std::snprintf(half, sizeof half, "%.1f", 0.5);
    std::printf("%s: 0.5 prints as %s\n", locale, half);
    auto* f = static_cast<const clap_plugin_factory*>(wr_entry_get_factory(CLAP_PLUGIN_FACTORY_ID));
    const clap_plugin* p = f->create_plugin(f, &kHost, WR_PLUGIN_ID);
    p->init(p);
    p->activate(p, 48000, 1, 512);
    p->start_processing(p);
    auto* c = static_cast<wr::EditorController*>(p->plugin_data);
    parse("params", c->paramsJson());
    parse("info", c->infoJson());
    parse("first poll", c->pollJson());
    auto list = parse("presets", c->presetsJson());
    uint32_t count = list.isArray() ? list.size() : 0;
    for (uint32_t i = 0; i < count; ++i) {
        std::string name(list[i]["name"].getString());
        c->loadPreset(int(i));
        play(p);
        auto poll = parse(name.c_str(), c->pollJson());
        if (poll.isObject() && std::string(poll["preset"]["name"].getString()) != name && failures++ < 8)
            std::printf("%s: the poll names the preset \"%s\"\n", name.c_str(), std::string(poll["preset"]["name"].getString()).c_str());
    }
    std::printf("%s: %u presets polled\n", locale, count);
    p->stop_processing(p);
    p->deactivate(p);
    p->destroy(p);
}
}  // namespace

int main() {
    wr_entry_init("");
    run("C");
    if (std::setlocale(LC_NUMERIC, "de_DE.UTF-8")) run("de_DE.UTF-8");
    else std::puts("de_DE.UTF-8 not installed: decimal-comma pass skipped");
    std::setlocale(LC_NUMERIC, "C");
    wr_entry_deinit();
    std::printf("%d failures\n", failures);
    return failures ? 1 : 0;
}
