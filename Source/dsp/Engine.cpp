#include "Engine.h"

namespace stcomp
{

//==============================================================================
juce::String LearnedGain::toString() const
{
    juce::StringArray a { juce::String (match.gainDb), juce::String (match.levelDb), juce::String (match.seconds) };
    for (auto& l : levels) for (float v : { l.middle, l.variance, l.weight, l.reach, l.gained, l.gainedWeight }) a.add (juce::String (v));
    return a.joinIntoString (" ");
}

LearnedGain LearnedGain::fromString (const juce::String& text)
{
    const auto a = juce::StringArray::fromTokens (text, " ", {});
    LearnedGain g;
    if (a.size() != size) return g;
    auto at = [&a] (int i, float lo, float hi) { const float v = a[i].getFloatValue(); return std::isfinite (v) ? juce::jlimit (lo, hi, v) : lo; };
    g.match = { at (0, st::dsp::LoudnessMatch::leastDb, st::dsp::LoudnessMatch::mostDb), at (1, -120.0f, 60.0f), at (2, 0.0f, (float) st::dsp::LoudnessMatch::memory) };
    for (int s = 0; s < kNumSlots; ++s)
    {
        const int i = 3 + 6 * s;
        g.levels[(size_t) s] = { at (i, -120.0f, 60.0f), at (i + 1, 0.0f, 2500.0f), at (i + 2, 0.0f, 1.0e6f), at (i + 3, 0.0f, 1.2f), at (i + 4, 0.0f, 1.0e6f), at (i + 5, 0.0f, 1.0e6f) };
    }
    return g;
}

LearnedGain Engine::getLearned() const noexcept
{
    const auto& from = newlyGiven ? given : kept;
    auto at = [&from] (int i) { return from[(size_t) i].load (std::memory_order_relaxed); };
    LearnedGain g;
    g.match = { at (0), at (1), at (2) };
    for (int s = 0; s < kNumSlots; ++s)
    {
        const int i = 3 + 6 * s;
        g.levels[(size_t) s] = { at (i), at (i + 1), at (i + 2), at (i + 3), at (i + 4), at (i + 5) };
    }
    return g;
}

void Engine::setLearned (const LearnedGain& g) noexcept
{
    store (given, g);
    newlyGiven = true;
    newStart = true;
}

void Engine::store (Numbers& to, const LearnedGain& g) noexcept
{
    auto put = [&to] (int i, float v) { to[(size_t) i].store (v, std::memory_order_relaxed); };
    put (0, g.match.gainDb);
    put (1, g.match.levelDb);
    put (2, g.match.seconds);
    for (int s = 0; s < kNumSlots; ++s)
    {
        const auto& l = g.levels[(size_t) s];
        int i = 3 + 6 * s;
        for (float v : { l.middle, l.variance, l.weight, l.reach, l.gained, l.gainedWeight }) put (i++, v);
    }
}

void Engine::keepLearned() noexcept
{
    if (newStart) return;             // (somebody has just given us something newer)
    LearnedGain g;
    g.match = match.getLearned();
    for (int s = 0; s < kNumSlots; ++s) g.levels[(size_t) s] = slots[(size_t) s].levels;
    store (kept, g);
    keptFor = settings;
}

void Engine::beginFromLearned() noexcept
{
    if (newlyGiven.exchange (false))
    {
        for (size_t i = 0; i < kept.size(); ++i) kept[i].store (given[i].load (std::memory_order_relaxed), std::memory_order_relaxed);
        keptFor = settings;
    }
    const auto g = getLearned();
    match.start (g.match);
    for (int s = 0; s < kNumSlots; ++s) slots[(size_t) s].levels = g.levels[(size_t) s];
    heardSince = history.getWritten();
    guesses = {};
    follow (keptFor, settings);
    if (! settings.measured) return;
    makeupDb.store (match.getGainDb(), std::memory_order_relaxed);
    matchGain.setTarget (settings.autoGain ? st::dsp::dbToGain (match.getGainDb()) : 1.0f);
}

void Engine::setOffline (bool b) noexcept
{
    if (b != std::exchange (offline, b)) newStart = true;
}

//==============================================================================
void Engine::prepare (double sampleRate, int maxBlockSize, int numChannels)
{
    fs = sampleRate > 0.0 ? sampleRate : 48000.0;
    maxBlock = juce::jmax (1, maxBlockSize);
    channels = juce::jlimit (1, 2, numChannels);

    for (auto& s : slots) s.prepare (fs, maxBlock, channels, quality);
    rawDelay.prepare (channels, kNumSlots * slots[0].getMaxLatency() + 1);

    for (auto* b : { &raw, &sum, &branch, &deltaBuf }) b->setSize (channels, maxBlock, false, true, true);
    inGainRamp.assign ((size_t) maxBlock, 1.0f);

    for (auto* s : { &inGain, &bypassAmount, &listenAmount, &deltaAmount, &rackGain, &matchGain, &untouched }) s->prepare (fs, fadeMs);
    passage.prepare (fs, 10.0);
    match.prepare (fs);

    frameLength = juce::jmax (16, juce::roundToInt (fs * 0.004));
    history.setFrameRate (fs / frameLength);
    for (auto& s : slots) s.history.setFrameRate (fs / frameLength);
    prepared = true;
    for (int i = 0; i < kNumSlots; ++i) slots[(size_t) i].setSettings (settings.slots[(size_t) i]);
    applySettings();
    reset();
}

void Engine::reset() noexcept
{
    parallel = settings.parallel;
    for (auto& s : slots) { s.active = false; s.reset(); }
    arrange (true);
    rawDelay.reset();
    inGain.setCurrentAndTarget (st::dsp::dbToGain (settings.inputDb));
    bypassAmount.setCurrentAndTarget (settings.bypass ? 1.0f : 0.0f);
    listenAmount.setCurrentAndTarget (listenAmount.getTarget());
    deltaRuns = settings.delta;
    deltaWarmUp = 0;
    deltaAmount.setCurrentAndTarget (settings.delta ? 1.0f : 0.0f);
    rackGain.setCurrentAndTarget (st::dsp::dbToGain (settings.rackDb));
    passage.setCurrentAndTarget (1.0f);
    newStart = false;
    beginFromLearned();
    matchGain.setCurrentAndTarget (matchGain.getTarget());
    frameCount = 0;
    frameIn = frameOut = frameGr = 0.0f;
    frameDet = -120.0f;
}

int Engine::latencyFor (int q, const EngineSettings& s) const noexcept
{
    int chain = 0, longest = 0;
    for (auto& slot : s.slots)
        if (slot.on)
        {
            const int l = slots[0].lookaheadFor (slot.lookaheadMs) + slots[0].oversamplingLatency (q);
            chain += l;
            longest = juce::jmax (longest, l);
        }
    return s.parallel ? longest : chain;
}

void Engine::setQuality (int index)
{
    quality = juce::jlimit (0, 3, index);
    if (! prepared) return;
    for (auto& s : slots) s.setQuality (quality);
    rawDelay.reset();
    arrange (true);
}

void Engine::setSettings (const EngineSettings& s) noexcept
{
    if (s == settings) return;   // called for every chunk: nothing below needs doing while nothing moves
    if (s.measured && ! settings.measured) newStart = true;
    else if (s.measured)
    {
        follow (settings, s);
        makeupDb.store (match.getGainDb(), std::memory_order_relaxed);
    }
    for (int i = 0; i < kNumSlots; ++i)
        if (! (s.slots[(size_t) i] == settings.slots[(size_t) i])) slots[(size_t) i].setSettings (s.slots[(size_t) i]);
    settings = s;
    applySettings();
}

void Engine::applySettings() noexcept
{
    const auto& s = settings;
    inGain.setTarget (st::dsp::dbToGain (s.inputDb));
    rackGain.setTarget (st::dsp::dbToGain (s.rackDb));
    bypassAmount.setTarget (s.bypass ? 1.0f : 0.0f);

    bool listens = false;
    for (int i = kNumSlots; --i >= 0;)
        if (s.slots[(size_t) i].on && s.slots[(size_t) i].listen) { listenSlot = i; listens = true; }
    listenAmount.setTarget (listens ? 1.0f : 0.0f);

    // the estimate belongs to each compressor, the measurement to all of them together
    for (int i = 0; i < kNumSlots; ++i)
    {
        const auto& slot = s.slots[(size_t) i];
        float mk = 0.0f;
        if (s.autoGain && ! s.measured)
            mk = Compressor::autoMakeupDb (slot.comp) + CharacterStage::driveCompensationDb (slot.character, slot.drive);
        slots[(size_t) i].makeup.setTarget (st::dsp::dbToGain (mk));
        if (i == 0 && ! s.measured) makeupDb.store (mk, std::memory_order_relaxed);
    }
    matchGain.setTarget (s.autoGain && s.measured ? st::dsp::dbToGain (match.getGainDb()) : 1.0f);

    if (! prepared) return;
    arrange (false);
    if (s.delta && ! deltaRuns)
    {
        deltaRuns = true;
        deltaWarmUp = latency;
        for (auto& slot : slots) slot.clearDelta();
    }
    deltaAmount.setTarget (s.delta && deltaWarmUp <= 0 ? 1.0f : 0.0f);
}

/** Which compressors run, what share each has, and how late everything is. */
void Engine::arrange (bool atOnce) noexcept
{
    int audible = 0, running = 0;
    for (int i = 0; i < kNumSlots; ++i)
    {
        const auto& s = settings.slots[(size_t) i];
        audible += s.on && ! s.bypass ? 1 : 0;
        running += s.on || slots[(size_t) i].active ? 1 : 0;
    }
    if (settings.parallel == parallel)  passage.setTarget (1.0f);
    else if (atOnce || running < 2)     parallel = settings.parallel;      // (one alone is the same either way)
    else                                passage.setTarget (0.0f);          // process() goes on from there

    int chain = 0, longest = 0;
    for (int i = 0; i < kNumSlots; ++i)
        if (settings.slots[(size_t) i].on)
        {
            const int l = slots[(size_t) i].getLatencySamples();
            chain += l;
            longest = juce::jmax (longest, l);
        }
    latency = parallel ? longest : chain;
    rawDelay.setDelay (latency);

    auto move = [atOnce] (st::dsp::LinearSmoother& s, float target) { if (atOnce) s.setCurrentAndTarget (target); else s.setTarget (target); };
    int before = 0;
    for (int i = 0; i < kNumSlots; ++i)
    {
        const auto& s = settings.slots[(size_t) i];
        auto& slot = slots[(size_t) i];
        if (s.on && ! slot.active)
        {
            slot.reset();
            slot.share.setCurrentAndTarget (0.0f);
            slot.active = true;
        }
        const int l = slot.getLatencySamples();
        // one that is taken out fades, unless the rack is no longer as late as it is
        if (! s.on && slot.active && (atOnce || (parallel ? l > latency : l > 0)))
        {
            slot.active = false;
            slot.share.setCurrentAndTarget (0.0f);
        }
        move (slot.share, ! s.on || s.bypass ? 0.0f : parallel ? 1.0f / (float) audible : 1.0f);
        slot.setPlace (parallel ? 0 : before, parallel ? latency - l : 0);
        if (s.on) before += l;
    }
    move (untouched, parallel && audible == 0 ? 1.0f : 0.0f);
}

bool Engine::tapsDetector() const noexcept
{
    const int shown = tapSlot.load (std::memory_order_relaxed);
    if (parallel || tap.load (std::memory_order_relaxed) == nullptr || ! slots[(size_t) shown].active || settings.slots[(size_t) shown].externalSidechain) return false;
    for (int i = 0; i < shown; ++i) if (slots[(size_t) i].active) return true;
    return false;
}

/** What was measured with other settings, for these. */
void Engine::follow (const EngineSettings& was, const EngineSettings& now) noexcept
{
    // (what comes after the measurement, or is only listened to, changes nothing it goes by)
    auto before = was;
    before.rackDb = now.rackDb;
    before.autoGain = now.autoGain;
    before.measured = now.measured;
    before.delta = now.delta;
    before.bypass = now.bypass;
    for (size_t i = 0; i < kNumSlots; ++i) before.slots[i].listen = now.slots[i].listen;
    if (before == now) return;

    const auto e = expectChange (was, now);
    const float gain = match.getGainDb();
    auto isHeard = [] (const SlotSettings& s) { return s.on && ! s.bypass; };
    if (std::any_of (now.slots.begin(), now.slots.end(), isHeard))
        match.expect (e.changeDb, e.doubt, juce::jlimit (0.1f, 0.6f, 0.001f * (e.changeDb < 0.0f ? 4.0f * e.attackMs : 2.0f * e.releaseMs)));
    else
        match.expect (gain);      // nothing is done to the signal: no need to guess
    // more gain comes in step with the compressors, so that nothing they haven't caught yet jumps out
    if (! now.autoGain || match.getGainDb() <= gain) return;
    matchGain.setRampLength ((int) (fs * 0.001 * juce::jlimit (80.0f, 300.0f, 3.0f * e.attackMs)));
    matchGain.setTarget (st::dsp::dbToGain (match.getGainDb()));
    matchGain.setRampLength ((int) (fs * 0.001 * fadeMs));
}

//==============================================================================
/** What can't be worked out of a change in one compressor: 0..1, in proportion to how far a control moves. */
static float unforeseen (const SlotSettings& a, const SlotSettings& b) noexcept
{
    if (a.comp.style != b.comp.style || a.externalSidechain != b.externalSidechain) return 0.5f;
    auto octaves = [] (float x, float y) { return std::abs (std::log2 (juce::jmax (0.01f, y) / juce::jmax (0.01f, x))); };
    const auto& p = a.sidechain;
    const auto& q = b.sidechain;
    const float far = octaves (a.comp.attackMs, b.comp.attackMs) + octaves (a.comp.releaseMs, b.comp.releaseMs)
                      + (std::abs (a.comp.holdMs - b.comp.holdMs) + std::abs (a.lookaheadMs - b.lookaheadMs)) / 10.0f
                      + (a.comp.autoRelease != b.comp.autoRelease ? 1.0f : 0.0f) + 2.0f * std::abs (a.comp.stereoLink - b.comp.stereoLink)
                      + octaves (p.lowCutHz, q.lowCutHz) + octaves (p.highCutHz, q.highCutHz) + octaves (p.bellHz, q.bellHz)
                      + octaves (p.bellQ, q.bellQ) + std::abs (p.bellGainDb - q.bellGainDb) / 6.0f;
    return 0.15f * juce::jmin (1.0f, far);
}

/** How much louder or quieter the wet signal is going to be (dB, without the output gains). Each compressor's curve over the levels
    its detector has heard, as far as it has followed that curve until now. The levels move by what changes in front of it, and stay
    moved: the next change goes on from there, also when nothing has played in between. */
Engine::Expected Engine::expectChange (const EngineSettings& was, const EngineSettings& now) noexcept
{
    Expected e;
    std::array<st::dsp::LevelSpread, kNumSlots> heard;
    for (size_t i = 0; i < kNumSlots; ++i) heard[i] = slots[i].levels;
    int known = -1;
    for (int i = kNumSlots; --i >= 0;)
        if (heard[(size_t) i].weight > 0.0f && ! was.slots[(size_t) i].externalSidechain) known = i;

    auto attackOf = [] (const SlotSettings& s)
    {
        const auto& spec = getStyleInfo (s.comp.style).stages[0];
        return spec.fixedAttackMs >= 0.0f ? spec.fixedAttackMs : juce::jmax (spec.minAttackMs, s.comp.attackMs);
    };
    auto releaseOf = [] (const SlotSettings& s)
    {
        const auto& spec = getStyleInfo (s.comp.style).stages[0];
        return (spec.fixedReleaseMs >= 0.0f ? spec.fixedReleaseMs : s.comp.releaseMs) * spec.releaseScale;
    };
    // how far a compressor gets along its curve: by what the detector of `from` has heard lately, or by the attack alone
    auto guess = [&] (const SlotSettings& s, size_t from, float shift)
    {
        const float r = s.externalSidechain ? 0.0f : heard[from].reachIn (slots[from].history, heardSince,
                            [&] (float db) { return Compressor::staticGainDb (db + shift, s.comp); }, attackOf (s), releaseOf (s), getStyleInfo (s.comp.style).stages[0].feedback);
        return r > 0.0f ? r : st::dsp::LevelSpread::reachFor (attackOf (s));
    };
    const std::uint32_t at = history.getWritten();
    // what the gain alone does; its detector `shift` dB above the levels
    auto curveOf = [] (const SlotSettings& s, const st::dsp::LevelSpread& levels, float shift)
    {
        return levels.through ([&] (float db) { return Compressor::staticGainDb (db + shift, s.comp); });
    };
    // and with Drive and Mix
    auto gainOf = [] (const SlotSettings& s, const st::dsp::LevelSpread& levels, float shift, float reach)
    {
        if (! s.on || s.bypass) return 0.0f;
        return levels.through ([&] (float db)
        {
            const float det = db + shift, gr = reach * Compressor::staticGainDb (det, s.comp);
            // (a detector hears peaks: the signal itself is about 6 dB lower)
            const float wet = st::dsp::dbToGain (gr + CharacterStage::expectedGainDb (s.character, s.drive, det - s.sidechain.gainDb + gr - 6.0f));
            return st::dsp::gainToDb (1.0f + s.mix * (wet - 1.0f));
        });
    };

    std::array<float, kNumSlots> gainWas {}, gainNow {}, fedWas {};
    float upWas = 0.0f, upNow = 0.0f;
    for (size_t i = 0; i < kNumSlots; ++i)
    {
        const auto& a = was.slots[i];
        const auto& b = now.slots[i];
        fedWas[i] = upWas;
        const bool own = heard[i].weight > 0.0f;
        if (! own && known < 0) continue;
        auto& levels = own ? heard[i] : heard[(size_t) known];
        const float offset = own ? 0.0f : upWas - fedWas[(size_t) known] + a.sidechain.gainDb - was.slots[(size_t) known].sidechain.gainDb;
        const float shift = (b.externalSidechain ? 0.0f : upNow - upWas + now.inputDb - was.inputDb) + b.sidechain.gainDb - a.sidechain.gainDb;
        if (! a.on && ! b.on)
        {
            if (own) slots[i].levels.middle += shift;
            continue;
        }
        // (one that only gets louder or quieter behind its gain goes on as it does)
        const bool moves = ! own || shift != 0.0f || a.on != b.on || ! (a.comp == b.comp) || ! (a.sidechain == b.sidechain) || a.externalSidechain != b.externalSidechain;
        const size_t from = own ? i : (size_t) known;
        const float asked = curveOf (a, levels, 0.0f);
        // (while a control is dragged, what was worked out for the step before, as long as there is nothing newer to go by)
        auto& last = guesses[i];
        const float guessed = ! moves ? st::dsp::LevelSpread::reachFor (attackOf (a)) : last.reach > 0.0f && last.at == at ? last.reach : guess (a, from, offset);
        if (moves) last = { guess (b, from, offset + shift), at };
        const float reach = own ? levels.reachAt (asked, guessed) : guessed,
                    then = ! moves ? reach : juce::jlimit (0.05f, 1.2f, (own ? levels.reachAt (asked, guessed, true) : guessed) * last.reach / guessed);
        gainWas[i] = gainOf (a, levels, offset, reach);
        gainNow[i] = gainOf (b, levels, offset + shift, then);
        if (! was.parallel && a.on && ! a.bypass) upWas += gainWas[i] + a.outputDb;
        if (! now.parallel && b.on && ! b.bypass) upNow += gainNow[i] + b.outputDb;
        const float unsure = a.on && b.on ? unforeseen (a, b) : 0.0f;
        e.doubt = juce::jmax (e.doubt, unsure);
        if (moves || a.bypass != b.bypass)
        {
            e.attackMs = juce::jmax (e.attackMs, attackOf (b));
            e.releaseMs = juce::jmax (e.releaseMs, releaseOf (b));
        }
        if (own && moves)
        {
            const float will = then * curveOf (b, levels, shift);
            slots[i].levels.move (shift, then, will, std::exp (-0.7f * std::abs (will - st::dsp::powerToDb (levels.gained))) * (1.0f - unsure));
        }
    }
    if (was.channelMode != now.channelMode) e.doubt = juce::jmax (e.doubt, 0.5f);

    auto total = [] (const EngineSettings& s, const std::array<float, kNumSlots>& gain)
    {
        float chain = 0.0f, out = 0.0f, wet = 0.0f;
        int audible = 0;
        for (size_t i = 0; i < kNumSlots; ++i)
            if (s.slots[i].on && ! s.slots[i].bypass)
            {
                const float og = st::dsp::dbToGain (s.slots[i].outputDb);
                chain += gain[i];
                out += og;
                wet += og * st::dsp::dbToGain (gain[i]);
                ++audible;
            }
        return s.parallel && audible > 1 ? st::dsp::gainToDb (wet / out) : chain;
    };
    e.changeDb = total (now, gainNow) - total (was, gainWas);
    return e;
}

//==============================================================================
/** One compressor, and nothing in use that came with the rack. */
bool Engine::isPlainSingle() const noexcept
{
    for (size_t i = 1; i < kNumSlots; ++i) if (slots[i].active) return false;
    auto rests = [] (const st::dsp::LinearSmoother& s, float at) { return ! s.isSmoothing() && juce::exactlyEqual (s.getCurrent(), at); };
    return slots[0].active && rests (slots[0].share, 1.0f) && ! settings.measured && rests (matchGain, 1.0f) && rests (rackGain, 1.0f)
           && rests (passage, 1.0f) && ! deltaRuns;
}

void Engine::process (juce::AudioBuffer<float>& main, const juce::AudioBuffer<float>* sidechain, int n) noexcept
{
    using namespace st::dsp;
    n = juce::jmin (n, maxBlock);
    const int numCh = juce::jmin (channels, main.getNumChannels());
    if (n <= 0 || numCh <= 0) return;
    float* d[2] = { main.getWritePointer (0), numCh > 1 ? main.getWritePointer (1) : nullptr };

    if (fromSilence.exchange (false) && settings.measured) reset();
    if (parallel != settings.parallel && ! passage.isSmoothing())       // faded out: now the other way round
    {
        arrange (true);
        for (auto& s : slots) s.clearPlace();
        passage.setTarget (1.0f);
    }
    if (newStart.exchange (false)) beginFromLearned();

    // ---- keep the raw input (bypass / mix dry) when needed; apply input gain & peak in one SIMD pass
    const bool single = isPlainSingle();
    const auto& first = slots[0];
    const bool inGainMoves = inGain.isSmoothing();
    const float inGainNow = inGain.getCurrent();
    const bool anySmoothing = inGainMoves || first.makeup.isSmoothing() || first.mixAmount.isSmoothing()
                              || first.outGain.isSmoothing() || bypassAmount.isSmoothing() || listenAmount.isSmoothing();
    const bool listening = listenAmount.isSmoothing() || listenAmount.getCurrent() > 0.0f;
    const bool needRaw = ! single || anySmoothing || latency > 0 || first.mixAmount.getCurrent() < 1.0f || bypassAmount.getCurrent() > 0.0f;

    float inPeak = 0.0f;
    if (inGainMoves) inGain.fillRamp (inGainRamp.data(), n);
    for (int c = 0; c < numCh; ++c)
    {
        float* x = d[c];
        if (needRaw)
        {
            float* r = raw.getWritePointer (c);
            std::memcpy (r, x, (size_t) n * sizeof (float));
            rawDelay.processChannel (c, r, n);
        }
        else
        {
            // Keep rawDelay warm in case lookahead moves from 0 to >0 mid-stream (delay == 0 only writes x into ring)
            rawDelay.processChannel (c, x, n);
        }
        if (inGainMoves)
        {
            const float* ramp = inGainRamp.data();
            Float4 vMax = four (0.0f);
            int i = 0;
            for (; i + 4 <= n; i += 4)
            {
                const Float4 vx = load4 (x + i) * load4 (ramp + i);
                store4 (x + i, vx);
                vMax = larger (vMax, magnitude (vx));
            }
            float pk = juce::jmax (juce::jmax (lane (vMax, 0), lane (vMax, 1)), juce::jmax (lane (vMax, 2), lane (vMax, 3)));
            for (; i < n; ++i) { x[i] *= ramp[i]; pk = juce::jmax (pk, std::abs (x[i])); }
            inPeak = juce::jmax (inPeak, pk);
        }
        else if (! juce::exactlyEqual (inGainNow, 1.0f))
        {
            const Float4 vg = four (inGainNow);
            Float4 vMax = four (0.0f);
            int i = 0;
            for (; i + 4 <= n; i += 4)
            {
                const Float4 vx = load4 (x + i) * vg;
                store4 (x + i, vx);
                vMax = larger (vMax, magnitude (vx));
            }
            float pk = juce::jmax (juce::jmax (lane (vMax, 0), lane (vMax, 1)), juce::jmax (lane (vMax, 2), lane (vMax, 3)));
            for (; i < n; ++i) { x[i] *= inGainNow; pk = juce::jmax (pk, std::abs (x[i])); }
            inPeak = juce::jmax (inPeak, pk);
        }
        else
        {
            inPeak = juce::jmax (inPeak, peakOf (x, n));
        }
    }
    rawDelay.advance (n);

    CompSlot::Block block;
    block.numCh = numCh;
    block.n = n;
    block.mode = (ChannelMode) juce::jlimit (0, 5, settings.channelMode);
    block.key = sidechain;
    block.listening = listening;
    if (single) processSingle (d, block, inGainMoves, inGainNow, anySmoothing);
    else        processRack (d, block, inGainMoves ? inGain.getCurrent() : inGainNow);

    // ---- meters + history
    grDb.store (blockGain, std::memory_order_relaxed);
    detectorDb.store (blockDetector, std::memory_order_relaxed);
    frameIn = juce::jmax (frameIn, inPeak);
    frameOut = juce::jmax (frameOut, blockPeak);
    frameGr = st::LevelHistory::strongerGain (frameGr, blockGain);
    frameDet = juce::jmax (frameDet, blockDetector);
    if (single) slots[0].meter (inPeak, blockPeak, blockGain, blockDetector);
    frameCount += n;
    while (frameCount >= frameLength)
    {
        frameCount -= frameLength;
        history.push ({ gainToDb (frameIn, -120.0f), gainToDb (frameOut, -120.0f), frameGr, frameDet });
        for (auto& s : slots) s.pushFrame();     // in step, so that a display can go from one to the other
        frameIn = frameOut = frameGr = 0.0f;
        frameDet = -120.0f;
    }
}

/** What ST Comp was with one compressor: do not reorder anything here, old sessions depend on the last bit. */
void Engine::processSingle (float* const* d, CompSlot::Block block, bool inGainMoves, float inGainNow, bool anySmoothing) noexcept
{
    using namespace st::dsp;
    auto& slot = slots[0];
    auto& makeup = slot.makeup;
    auto& mixAmount = slot.mixAmount;
    auto& outGain = slot.outGain;
    const int numCh = block.numCh, n = block.n;
    const bool listening = block.listening;
    slot.feedDry (d, numCh, n);
    slot.compress (d, block);

    // ---- make-up, mix, output, listen, bypass (fused with outPeak)
    float outPeak = 0.0f;
    {
        const float* rw[2] = { raw.getReadPointer (0), numCh > 1 ? raw.getReadPointer (1) : nullptr };
        const float* ls[2] = { slot.getListen (0), numCh > 1 ? slot.getListen (1) : nullptr };
        if (anySmoothing)
        {
            auto finish = [] (float wet, float unchanged, float ig, float mx, float og)
            {
                const float dry = unchanged * ig;
                return (dry + mx * (wet - dry)) * og;
            };
            if (! inGainMoves) std::fill_n (inGainRamp.begin(), n, inGainNow);
            for (int i = 0; i < n; ++i)
            {
                const float mk = makeup.getNext(), mx = mixAmount.getNext(), og = outGain.getNext(),
                            bp = bypassAmount.getNext(), li = listenAmount.getNext();
                for (int c = 0; c < numCh; ++c)
                {
                    float y = finish (d[c][i] * mk, rw[c][i], inGainRamp[(size_t) i], mx, og);
                    if (listening) y += li * (ls[c][i] - y);
                    d[c][i] = y + bp * (rw[c][i] - y);
                }
            }
            for (int c = 0; c < numCh; ++c) outPeak = juce::jmax (outPeak, peakOf (d[c], n));
        }
        else
        {
            const float ig = inGainNow, mk = makeup.getCurrent(), mx = mixAmount.getCurrent(), og = outGain.getCurrent(),
                        bp = bypassAmount.getCurrent(), li = listening ? listenAmount.getCurrent() : 0.0f;
            const float s1 = (1.0f - bp) * (1.0f - li);
            const float wetG = s1 * og * mx * mk;
            const float dryG = s1 * og * (1.0f - mx) * ig + bp;
            const float lisG = (1.0f - bp) * li;
            if (dryG == 0.0f && lisG == 0.0f)
            {
                if (juce::exactlyEqual (wetG, 1.0f))
                {
                    for (int c = 0; c < numCh; ++c) outPeak = juce::jmax (outPeak, peakOf (d[c], n));
                }
                else
                {
                    const Float4 vW = four (wetG);
                    for (int c = 0; c < numCh; ++c)
                    {
                        float* x = d[c];
                        Float4 vMax = four (0.0f);
                        int i = 0;
                        for (; i + 4 <= n; i += 4)
                        {
                            const Float4 vx = load4 (x + i) * vW;
                            store4 (x + i, vx);
                            vMax = larger (vMax, magnitude (vx));
                        }
                        float pk = juce::jmax (juce::jmax (lane (vMax, 0), lane (vMax, 1)), juce::jmax (lane (vMax, 2), lane (vMax, 3)));
                        for (; i < n; ++i) { x[i] *= wetG; pk = juce::jmax (pk, std::abs (x[i])); }
                        outPeak = juce::jmax (outPeak, pk);
                    }
                }
            }
            else if (lisG == 0.0f)
            {
                const Float4 vW = four (wetG), vD = four (dryG);
                for (int c = 0; c < numCh; ++c)
                {
                    float* x = d[c];
                    const float* r = rw[c];
                    Float4 vMax = four (0.0f);
                    int i = 0;
                    for (; i + 4 <= n; i += 4)
                    {
                        const Float4 vx = vW * load4 (x + i) + vD * load4 (r + i);
                        store4 (x + i, vx);
                        vMax = larger (vMax, magnitude (vx));
                    }
                    float pk = juce::jmax (juce::jmax (lane (vMax, 0), lane (vMax, 1)), juce::jmax (lane (vMax, 2), lane (vMax, 3)));
                    for (; i < n; ++i) { x[i] = wetG * x[i] + dryG * r[i]; pk = juce::jmax (pk, std::abs (x[i])); }
                    outPeak = juce::jmax (outPeak, pk);
                }
            }
            else
            {
                const Float4 vW = four (wetG), vD = four (dryG), vL = four (lisG);
                for (int c = 0; c < numCh; ++c)
                {
                    float* x = d[c];
                    const float* r = rw[c];
                    const float* l = ls[c];
                    Float4 vMax = four (0.0f);
                    int i = 0;
                    for (; i + 4 <= n; i += 4)
                    {
                        const Float4 vx = vW * load4 (x + i) + vD * load4 (r + i) + vL * load4 (l + i);
                        store4 (x + i, vx);
                        vMax = larger (vMax, magnitude (vx));
                    }
                    float pk = juce::jmax (juce::jmax (lane (vMax, 0), lane (vMax, 1)), juce::jmax (lane (vMax, 2), lane (vMax, 3)));
                    for (; i < n; ++i) { x[i] = wetG * x[i] + dryG * r[i] + lisG * l[i]; pk = juce::jmax (pk, std::abs (x[i])); }
                    outPeak = juce::jmax (outPeak, pk);
                }
            }
        }
    }

    blockGain = slot.grDb.load (std::memory_order_relaxed);
    blockDetector = slot.getCompressor().getDetectorDb();
    blockPeak = outPeak;
}

void Engine::processRack (float* const* d, CompSlot::Block block, float inGainNow) noexcept
{
    using namespace st::dsp;
    const int numCh = block.numCh, n = block.n;
    const bool listening = block.listening, taps = tapsDetector();
    const float* rw[2] = { raw.getReadPointer (0), numCh > 1 ? raw.getReadPointer (1) : nullptr };

    float* taken[2] = { deltaBuf.getWritePointer (0), numCh > 1 ? deltaBuf.getWritePointer (1) : nullptr };
    if (deltaRuns) deltaBuf.clear (0, n);

    // ---- the compressors
    float gr = 0.0f, parts = 0.0f, user = parallel ? 0.0f : 1.0f;        // gain change in dB, as a sum of factors; the output gains
    blockDetector = -120.0f;
    bool firstOne = true;
    if (parallel) sum.clear (0, n);
    // the output gain at the very end is none of the measurement's business, also while it moves
    LinearSmoother* lastGain = nullptr;
    int running = 0;
    for (auto& slot : slots)
        if (slot.active)
            lastGain = (++running == 1 || ! parallel) && ! slot.share.isSmoothing() && juce::exactlyEqual (slot.share.getCurrent(), 1.0f) ? &slot.outGain : nullptr;
    for (int i = 0; i < kNumSlots; ++i)
    {
        auto& slot = slots[(size_t) i];
        if (! slot.active) continue;
        block.output = &slot.outGain != lastGain;
        block.listening = listening && i == listenSlot;
        block.tap = taps && i == tapSlot.load (std::memory_order_relaxed) ? tap.load (std::memory_order_relaxed) : nullptr;
        if (parallel)
        {
            float* b[2] = { branch.getWritePointer (0), numCh > 1 ? branch.getWritePointer (1) : nullptr };
            for (int c = 0; c < numCh; ++c) std::memcpy (b[c], d[c], (size_t) n * sizeof (float));
            slot.process (b, block, sum.getArrayOfWritePointers(), deltaRuns ? taken : nullptr);
        }
        else slot.process (d, block, nullptr, deltaRuns ? taken : nullptr);

        const float share = slot.share.getCurrent(), strongest = slot.grDb.load (std::memory_order_relaxed), og = block.output ? slot.outGain.getCurrent() : 1.0f;
        gr += share * strongest;
        parts += share * dbToGain (strongest);
        user = parallel ? user + share * og : user * (1.0f + share * (og - 1.0f));
        if (std::exchange (firstOne, false)) blockDetector = slot.getCompressor().getDetectorDb();
        if (! settings.slots[(size_t) i].on && ! slot.share.isSmoothing()) slot.active = false;      // faded out
    }
    if (parallel)
    {
        const bool moves = untouched.isSmoothing();
        if (moves || untouched.getCurrent() > 0.0f)
        {
            const float from = untouched.getCurrent() * inGainNow, to = untouched.skip (n) * inGainNow, step = (to - from) / (float) n;
            for (int c = 0; c < numCh; ++c)
                for (int i = 0; i < n; ++i) sum.getWritePointer (c)[i] += (from + step * (float) i) * rw[c][i];
            parts += untouched.getCurrent();
            user += untouched.getCurrent();
        }
        for (int c = 0; c < numCh; ++c) std::memcpy (d[c], sum.getReadPointer (c), (size_t) n * sizeof (float));
        gr = gainToDb (parts);
    }
    blockGain = std::abs (gr) < 1.0e-4f ? 0.0f : gr;

    // ---- measured make-up: all of them against the input, without what the output gains are meant to do
    if (settings.measured)
    {
        const bool moved = match.measure (rw, d, numCh, n, inGainNow, 1.0f / juce::jmax (0.01f, user));
        const float keep = 1.0f - (float) n / (float) (fs * LoudnessMatch::memory);
        for (auto& slot : slots)
            if (slot.active)
            {
                const float det = slot.getCompressor().getDetectorDb();
                slot.levels.add (det, slot.getSettings().externalSidechain ? (float) match.getLastPower() : det > LoudnessMatch::gateDb ? dbToGain (2.0f * det) : 0.0f, keep, slot.getMeanGainDb());
            }
        if (moved)
        {
            makeupDb.store (match.getGainDb(), std::memory_order_relaxed);
            if (settings.autoGain) matchGain.setTarget (dbToGain (match.getGainDb()));
            if (! offline) keepLearned();
        }
    }

    // ---- Auto Gain and rack output, Delta, listen, bypass
    if (deltaRuns && deltaWarmUp > 0 && (deltaWarmUp -= n) <= 0) deltaAmount.setTarget (settings.delta ? 1.0f : 0.0f);
    const float* ls[2] = { slots[(size_t) listenSlot].getListen (0), numCh > 1 ? slots[(size_t) listenSlot].getListen (1) : nullptr };
    const bool moves = matchGain.isSmoothing() || rackGain.isSmoothing() || passage.isSmoothing() || deltaAmount.isSmoothing()
                       || listenAmount.isSmoothing() || bypassAmount.isSmoothing() || (lastGain != nullptr && lastGain->isSmoothing());
    if (moves)
        for (int i = 0; i < n; ++i)
        {
            const float g = matchGain.getNext() * rackGain.getNext() * passage.getNext() * (lastGain != nullptr ? lastGain->getNext() : 1.0f), dl = deltaAmount.getNext(), li = listenAmount.getNext(), bp = bypassAmount.getNext();
            for (int c = 0; c < numCh; ++c)
            {
                float y = g * d[c][i];
                if (deltaRuns) y += dl * (taken[c][i] - y);
                if (listening) y += li * (ls[c][i] - y);
                d[c][i] = y + bp * (rw[c][i] - y);
            }
        }
    else
    {
        const float bp = bypassAmount.getCurrent(), li = listening ? listenAmount.getCurrent() : 0.0f, dl = deltaRuns ? deltaAmount.getCurrent() : 0.0f;
        const float wet = matchGain.getCurrent() * rackGain.getCurrent() * passage.getCurrent() * (lastGain != nullptr ? lastGain->getCurrent() : 1.0f) * (1.0f - dl) * (1.0f - li) * (1.0f - bp);
        const float deltaG = dl * (1.0f - li) * (1.0f - bp), listenG = li * (1.0f - bp);
        for (int c = 0; c < numCh; ++c)
        {
            float* x = d[c];
            if (! juce::exactlyEqual (wet, 1.0f)) for (int i = 0; i < n; ++i) x[i] *= wet;
            if (deltaG > 0.0f)  for (int i = 0; i < n; ++i) x[i] += deltaG * taken[c][i];
            if (listenG > 0.0f) for (int i = 0; i < n; ++i) x[i] += listenG * ls[c][i];
            if (bp > 0.0f)      for (int i = 0; i < n; ++i) x[i] += bp * rw[c][i];
        }
    }
    if (deltaRuns && ! settings.delta && ! deltaAmount.isSmoothing()) deltaRuns = false;

    blockPeak = 0.0f;
    for (int c = 0; c < numCh; ++c) blockPeak = juce::jmax (blockPeak, peakOf (d[c], n));
}

} // namespace stcomp
