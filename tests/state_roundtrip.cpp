// Saves a randomized state from one instance, loads it into a fresh one and compares every value.
#include <clap/clap.h>

#include <cstdio>
#include <cstring>
#include <random>
#include <string>

#include "entry_impl.hpp"
#include "params.hpp"

namespace {
const clap_host kHost{CLAP_VERSION_INIT, nullptr, "test", "", "", "0",
                      [](const clap_host*, const char*) -> const void* { return nullptr; },
                      [](const clap_host*) {}, [](const clap_host*) {}, [](const clap_host*) {}};

const clap_plugin* create() {
    auto* f = static_cast<const clap_plugin_factory*>(wr_entry_get_factory(CLAP_PLUGIN_FACTORY_ID));
    auto* p = f->create_plugin(f, &kHost, WR_PLUGIN_ID);
    p->init(p);
    return p;
}
}  // namespace

int main() {
    wr_entry_init("");
    auto& defs = wr::paramDefs();
    std::mt19937 rng(42);
    const clap_plugin* a = create();
    auto* params = static_cast<const clap_plugin_params*>(a->get_extension(a, CLAP_EXT_PARAMS));
    auto* state = static_cast<const clap_plugin_state*>(a->get_extension(a, CLAP_EXT_STATE));

    // randomize through params.flush, the way a host would outside of processing
    std::vector<clap_event_param_value> evs;
    for (auto& d : defs) {
        clap_event_param_value ev{};
        ev.header = {sizeof ev, 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE, 0};
        ev.param_id = d.id;
        ev.note_id = -1, ev.port_index = -1, ev.channel = -1, ev.key = -1;
        double v = std::uniform_real_distribution<double>(d.min, d.max)(rng);
        ev.value = d.kind == wr::Kind::Float ? v : std::round(v);
        evs.push_back(ev);
    }
    clap_input_events in{&evs, [](const clap_input_events* l) { return uint32_t(static_cast<std::vector<clap_event_param_value>*>(l->ctx)->size()); },
                         [](const clap_input_events* l, uint32_t i) -> const clap_event_header* {
                             return &(*static_cast<std::vector<clap_event_param_value>*>(l->ctx))[i].header;
                         }};
    clap_output_events out{nullptr, [](const clap_output_events*, const clap_event_header*) { return true; }};
    params->flush(a, &in, &out);

    std::string blob;
    clap_ostream os{&blob, [](const clap_ostream* s, const void* buf, uint64_t n) -> int64_t {
                        static_cast<std::string*>(s->ctx)->append(static_cast<const char*>(buf), n);
                        return int64_t(n);
                    }};
    if (!state->save(a, &os)) return std::puts("save failed"), 1;

    const clap_plugin* b = create();
    auto* stateB = static_cast<const clap_plugin_state*>(b->get_extension(b, CLAP_EXT_STATE));
    auto* paramsB = static_cast<const clap_plugin_params*>(b->get_extension(b, CLAP_EXT_PARAMS));
    struct R { std::string* s; size_t pos; } r{&blob, 0};
    clap_istream is{&r, [](const clap_istream* s, void* buf, uint64_t n) -> int64_t {
                        auto* rr = static_cast<R*>(s->ctx);
                        size_t k = std::min<size_t>(n, 7);  // small reads, like the validator
                        k = std::min(k, rr->s->size() - rr->pos);
                        std::memcpy(buf, rr->s->data() + rr->pos, k);
                        rr->pos += k;
                        return int64_t(k);
                    }};
    if (!stateB->load(b, &is)) return std::puts("load failed"), 1;
    int bad = 0;
    for (size_t i = 0; i < defs.size(); ++i) {
        double va = 0, vb = 0;
        params->get_value(a, defs[i].id, &va);
        paramsB->get_value(b, defs[i].id, &vb);
        if (std::fabs(va - vb) > 1e-9 && bad++ < 8) std::printf("%s: %.6f vs %.6f\n", defs[i].key, va, vb);
    }
    std::printf("%d of %zu differ; state %zu bytes\n", bad, defs.size(), blob.size());
    a->destroy(a);
    b->destroy(b);
    return bad ? 1 : 0;
}
