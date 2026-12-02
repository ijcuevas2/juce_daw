// A tiny CLAP plugin used by `JuceDAW --selftest` to exercise the CLAP host:
// stereo in/out, one "Gain" parameter (0..2), a note port (CLAP + MIDI dialects) that
// plays a sine per held key, and state save/load. Note 0 crashes it on purpose (sandbox test). Built as JuceDAW_artefacts/<config>/JuceDAWTest.clap.
#include <clap/clap.h>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <array>

namespace
{
constexpr clap_id gainId = 1;
constexpr double twoPi = 6.283185307179586;

struct TestPlugin
{
    clap_plugin_t plugin {};
    const clap_host_t* host = nullptr;
    double sampleRate = 44100.0;
    double gain = 1.0;
    std::array<double, 128> phase {};
    std::array<bool, 128> held {};
};

TestPlugin* self (const clap_plugin_t* p) { return static_cast<TestPlugin*> (p->plugin_data); }

const char* const features[] = { CLAP_PLUGIN_FEATURE_AUDIO_EFFECT, CLAP_PLUGIN_FEATURE_UTILITY, nullptr };

const clap_plugin_descriptor_t descriptor = {
    CLAP_VERSION, "com.juce-daw.test-gain", "JuceDAW Test Gain", "JuceDAW", "", "", "", "1.0.0",
    "Gain plus a sine voice per held note (host test plugin)", features
};

// ---- audio ports ----
uint32_t portCount (const clap_plugin_t*, bool) { return 1; }
bool portGet (const clap_plugin_t*, uint32_t index, bool isInput, clap_audio_port_info_t* info)
{
    if (index != 0) return false;
    info->id = isInput ? 0 : 1;
    std::snprintf (info->name, sizeof (info->name), "%s", isInput ? "In" : "Out");
    info->flags = CLAP_AUDIO_PORT_IS_MAIN;
    info->channel_count = 2;
    info->port_type = CLAP_PORT_STEREO;
    info->in_place_pair = CLAP_INVALID_ID;
    return true;
}
const clap_plugin_audio_ports_t audioPorts { portCount, portGet };

// ---- note ports ----
uint32_t notePortCount (const clap_plugin_t*, bool isInput) { return isInput ? 1 : 0; }
bool notePortGet (const clap_plugin_t*, uint32_t index, bool isInput, clap_note_port_info_t* info)
{
    if (index != 0 || ! isInput) return false;
    info->id = 0;
    info->supported_dialects = CLAP_NOTE_DIALECT_CLAP | CLAP_NOTE_DIALECT_MIDI;
    info->preferred_dialect = CLAP_NOTE_DIALECT_CLAP;
    std::snprintf (info->name, sizeof (info->name), "Notes");
    return true;
}
const clap_plugin_note_ports_t notePorts { notePortCount, notePortGet };

// ---- params ----
uint32_t paramCount (const clap_plugin_t*) { return 1; }
bool paramInfo (const clap_plugin_t*, uint32_t index, clap_param_info_t* info)
{
    if (index != 0) return false;
    std::memset (info, 0, sizeof (*info));
    info->id = gainId;
    info->flags = CLAP_PARAM_IS_AUTOMATABLE;
    std::snprintf (info->name, sizeof (info->name), "Gain");
    info->min_value = 0.0;
    info->max_value = 2.0;
    info->default_value = 1.0;
    return true;
}
bool paramValue (const clap_plugin_t* p, clap_id id, double* v) { if (id != gainId) return false; *v = self (p)->gain; return true; }
bool paramToText (const clap_plugin_t*, clap_id id, double v, char* out, uint32_t size)
{
    if (id != gainId) return false;
    std::snprintf (out, size, "%.2fx", v);
    return true;
}
bool paramFromText (const clap_plugin_t*, clap_id id, const char* text, double* v)
{
    if (id != gainId) return false;
    *v = std::atof (text);
    return true;
}
void applyEvent (TestPlugin& s, const clap_event_header_t* e)
{
    if (e->space_id != CLAP_CORE_EVENT_SPACE_ID) return;
    if (e->type == CLAP_EVENT_PARAM_VALUE)
    {
        auto* pv = reinterpret_cast<const clap_event_param_value_t*> (e);
        if (pv->param_id == gainId) s.gain = pv->value;
    }
    else if (e->type == CLAP_EVENT_NOTE_ON || e->type == CLAP_EVENT_NOTE_OFF)
    {
        auto* n = reinterpret_cast<const clap_event_note_t*> (e);
        if (n->key == 0 && e->type == CLAP_EVENT_NOTE_ON) std::abort();   // deliberate crash, for the sandbox test
        if (n->key >= 0 && n->key < 128) s.held[(size_t) n->key] = e->type == CLAP_EVENT_NOTE_ON;
    }
    else if (e->type == CLAP_EVENT_MIDI)
    {
        auto* m = reinterpret_cast<const clap_event_midi_t*> (e);
        const int status = m->data[0] & 0xF0;
        if (status == 0x90 || status == 0x80) s.held[m->data[1] & 0x7F] = status == 0x90 && m->data[2] > 0;
    }
}
void paramFlush (const clap_plugin_t* p, const clap_input_events_t* in, const clap_output_events_t*)
{
    for (uint32_t i = 0, n = in->size (in); i < n; ++i) applyEvent (*self (p), in->get (in, i));
}
const clap_plugin_params_t params { paramCount, paramInfo, paramValue, paramToText, paramFromText, paramFlush };

// ---- state ----
bool stateSave (const clap_plugin_t* p, const clap_ostream_t* out)
{
    const double g = self (p)->gain;
    return out->write (out, &g, sizeof (g)) == (int64_t) sizeof (g);
}
bool stateLoad (const clap_plugin_t* p, const clap_istream_t* in)
{
    double g = 0;
    if (in->read (in, &g, sizeof (g)) != (int64_t) sizeof (g)) return false;
    self (p)->gain = g;
    return true;
}
const clap_plugin_state_t state { stateSave, stateLoad };

// ---- plugin ----
bool init (const clap_plugin_t*) { return true; }
void destroy (const clap_plugin_t* p) { delete self (p); }
bool activate (const clap_plugin_t* p, double sr, uint32_t, uint32_t) { self (p)->sampleRate = sr; return true; }
void deactivate (const clap_plugin_t*) {}
bool startProcessing (const clap_plugin_t*) { return true; }
void stopProcessing (const clap_plugin_t*) {}
void reset (const clap_plugin_t* p) { self (p)->held.fill (false); }

clap_process_status process (const clap_plugin_t* p, const clap_process_t* proc)
{
    auto& s = *self (p);
    const uint32_t numEvents = proc->in_events->size (proc->in_events);
    uint32_t nextEvent = 0;
    for (uint32_t i = 0; i < proc->frames_count; ++i)
    {
        while (nextEvent < numEvents)
        {
            auto* e = proc->in_events->get (proc->in_events, nextEvent);
            if (e->time > i) break;
            applyEvent (s, e);
            ++nextEvent;
        }
        double voice = 0;
        for (int k = 0; k < 128; ++k)
            if (s.held[(size_t) k])
            {
                const double f = 440.0 * std::pow (2.0, (k - 69) / 12.0);
                voice += 0.25 * std::sin (s.phase[(size_t) k]);
                s.phase[(size_t) k] += twoPi * f / s.sampleRate;
                if (s.phase[(size_t) k] > twoPi) s.phase[(size_t) k] -= twoPi;
            }
        for (uint32_t ch = 0; ch < 2; ++ch)
        {
            const float in = proc->audio_inputs_count > 0 ? proc->audio_inputs[0].data32[ch][i] : 0.0f;
            proc->audio_outputs[0].data32[ch][i] = (float) ((in + voice) * s.gain);
        }
    }
    return CLAP_PROCESS_CONTINUE;
}

const void* getExtension (const clap_plugin_t*, const char* id)
{
    if (std::strcmp (id, CLAP_EXT_AUDIO_PORTS) == 0) return &audioPorts;
    if (std::strcmp (id, CLAP_EXT_NOTE_PORTS) == 0)  return &notePorts;
    if (std::strcmp (id, CLAP_EXT_PARAMS) == 0)      return &params;
    if (std::strcmp (id, CLAP_EXT_STATE) == 0)       return &state;
    return nullptr;
}
void onMainThread (const clap_plugin_t*) {}

// ---- factory ----
uint32_t factoryCount (const clap_plugin_factory_t*) { return 1; }
const clap_plugin_descriptor_t* factoryDescriptor (const clap_plugin_factory_t*, uint32_t index) { return index == 0 ? &descriptor : nullptr; }
const clap_plugin_t* factoryCreate (const clap_plugin_factory_t*, const clap_host_t* host, const char* id)
{
    if (std::strcmp (id, descriptor.id) != 0) return nullptr;
    auto* s = new TestPlugin();
    s->host = host;
    s->plugin = { &descriptor, s, init, destroy, activate, deactivate, startProcessing, stopProcessing, reset, process, getExtension, onMainThread };
    return &s->plugin;
}
const clap_plugin_factory_t factory { factoryCount, factoryDescriptor, factoryCreate };

bool entryInit (const char*) { return true; }
void entryDeinit() {}
const void* entryGetFactory (const char* id) { return std::strcmp (id, CLAP_PLUGIN_FACTORY_ID) == 0 ? &factory : nullptr; }
}

extern "C" CLAP_EXPORT const clap_plugin_entry_t clap_entry = { CLAP_VERSION, entryInit, entryDeinit, entryGetFactory };
