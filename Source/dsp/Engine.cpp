#include "Engine.h"

namespace stcomp
{

void Engine::prepare (double sampleRate, int maxBlockSize, int numChannels)
{
    fs = sampleRate > 0.0 ? sampleRate : 48000.0;
    maxBlock = juce::jmax (1, maxBlockSize);
    channels = juce::jlimit (1, 2, numChannels);

    oversampler.prepare (fs, maxBlock, channels, 3);
    oversampler.setFactorIndex (quality);

    int maxOs = 0;
    for (int q = 0; q < 4; ++q) maxOs = juce::jmax (maxOs, oversampler.getLatencySamples (q));
    maxLookahead = (int) std::ceil ((double) limits::lookaheadMaxMs * 0.001 * fs);
    lookahead.prepare (channels, maxLookahead + 1);
    rawDelay.prepare (channels, maxLookahead + maxOs + 1);

    comp.prepare (fs, maxBlock);
    character.prepare (fs * (double) st::dsp::Oversampler::factorForIndex (quality), channels);
    scEq.prepare (fs, channels);

    raw.setSize (channels, maxBlock, false, true, true);
    detector.setSize (channels, maxBlock, false, true, true);
    listenBuf.setSize (channels, maxBlock, false, true, true);
    inGainRamp.assign ((size_t) maxBlock, 1.0f);

    for (auto* s : { &inGain, &outGain, &makeup, &mixAmount, &bypassAmount, &listenAmount })
        s->prepare (fs, 20.0);

    frameLength = juce::jmax (16, juce::roundToInt (fs * 0.004));
    history.setFrameRate (fs / frameLength);
    prepared = true;
    applySettings();
    reset();
}

void Engine::reset() noexcept
{
    comp.reset();
    character.reset();
    scEq.reset();
    oversampler.reset();
    lookahead.reset();
    rawDelay.reset();
    inGain.setCurrentAndTarget (st::dsp::dbToGain (settings.inputDb));
    outGain.setCurrentAndTarget (st::dsp::dbToGain (settings.outputDb));
    mixAmount.setCurrentAndTarget (settings.mix);
    bypassAmount.setCurrentAndTarget (settings.bypass ? 1.0f : 0.0f);
    listenAmount.setCurrentAndTarget (settings.listen ? 1.0f : 0.0f);
    makeup.setCurrentAndTarget (st::dsp::dbToGain (makeupDb.load()));
    lastColour = 0.0f;
    frameCount = 0;
    frameIn = frameOut = frameGr = 0.0f;
    frameDet = -120.0f;
}

int Engine::latencyFor (int q, float lookaheadMs) const noexcept
{
    const int la = juce::jlimit (0, maxLookahead, (int) std::lround ((double) juce::jmax (0.0f, lookaheadMs) * 0.001 * fs));
    return la + oversampler.getLatencySamples (juce::jlimit (0, 3, q));
}

void Engine::updateLatency() noexcept
{
    lookaheadSamples = juce::jlimit (0, maxLookahead, (int) std::lround ((double) juce::jmax (0.0f, settings.lookaheadMs) * 0.001 * fs));
    latency = lookaheadSamples + oversampler.getLatencySamples (quality);
    lookahead.setDelay (lookaheadSamples);
    rawDelay.setDelay (latency);
}

void Engine::setQuality (int index)
{
    quality = juce::jlimit (0, 3, index);
    if (! prepared) return;
    oversampler.setFactorIndex (quality);
    character.prepare (fs * (double) st::dsp::Oversampler::factorForIndex (quality), channels);
    oversampler.reset();
    lookahead.reset();
    rawDelay.reset();
    updateLatency();
}

void Engine::setSettings (const EngineSettings& s) noexcept
{
    if (s == settings) return;   // called for every chunk: nothing below needs doing while nothing moves
    settings = s;
    applySettings();
}

void Engine::applySettings() noexcept
{
    const auto& s = settings;
    comp.setSettings (s.comp);
    scEq.setSettings (s.sidechain);
    inGain.setTarget (st::dsp::dbToGain (s.inputDb));
    outGain.setTarget (st::dsp::dbToGain (s.outputDb));
    mixAmount.setTarget (juce::jlimit (0.0f, 1.0f, s.mix));
    bypassAmount.setTarget (s.bypass ? 1.0f : 0.0f);
    listenAmount.setTarget (s.listen ? 1.0f : 0.0f);

    float mk = 0.0f;
    if (s.autoGain)
        mk = Compressor::autoMakeupDb (s.comp) + CharacterStage::driveCompensationDb (s.character, s.drive);
    makeupDb.store (mk, std::memory_order_relaxed);
    makeup.setTarget (st::dsp::dbToGain (mk));
    if (prepared) updateLatency();
}

void Engine::process (juce::AudioBuffer<float>& main, const juce::AudioBuffer<float>* sidechain, int n) noexcept
{
    using namespace st::dsp;
    n = juce::jmin (n, maxBlock);
    const int numCh = juce::jmin (channels, main.getNumChannels());
    if (n <= 0 || numCh <= 0) return;
    float* d[2] = { main.getWritePointer (0), numCh > 1 ? main.getWritePointer (1) : nullptr };

    // ---- keep the raw input (bypass / mix dry) when needed; apply input gain & peak in one SIMD pass
    const bool inGainMoves = inGain.isSmoothing();
    const float inGainNow = inGain.getCurrent();
    const bool anySmoothing = inGainMoves || makeup.isSmoothing() || mixAmount.isSmoothing()
                              || outGain.isSmoothing() || bypassAmount.isSmoothing() || listenAmount.isSmoothing();
    const bool listening = settings.listen || listenAmount.isSmoothing() || listenAmount.getCurrent() > 0.0f;
    const bool needRaw = anySmoothing || latency > 0 || mixAmount.getCurrent() < 1.0f || bypassAmount.getCurrent() > 0.0f;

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

    // ---- channel mode: which channels are detected and processed (M/S modes work on mid / side)
    const auto mode = (ChannelMode) juce::jlimit (0, 5, settings.channelMode);
    const bool stereo = numCh == 2;
    const bool ms = stereo && (mode == ChannelMode::midSide || mode == ChannelMode::mid || mode == ChannelMode::side);
    int first = 0, count = numCh;
    if (stereo && (mode == ChannelMode::mid || mode == ChannelMode::left)) count = 1;
    if (stereo && (mode == ChannelMode::side || mode == ChannelMode::right)) { first = 1; count = 1; }

    // ---- detector: avoid copying main -> detector when internal, no SC EQ, no lookahead overwrite, and no M/S/listen
    const bool ext = settings.externalSidechain && sidechain != nullptr && sidechain->getNumChannels() > 0
                     && sidechain->getNumSamples() >= n;
    const bool scActive = scEq.isActive();
    const float* detRead[2];
    if (! ext && ! scActive && ! ms && ! listening && lookaheadSamples == 0)
    {
        detRead[0] = d[0];
        detRead[1] = d[1];
    }
    else if (ext && ! scActive && ! ms && ! listening)
    {
        detRead[0] = sidechain->getReadPointer (0);
        detRead[1] = numCh > 1 ? sidechain->getReadPointer (juce::jmin (1, sidechain->getNumChannels() - 1)) : nullptr;
    }
    else
    {
        float* det[2] = { detector.getWritePointer (0), numCh > 1 ? detector.getWritePointer (1) : nullptr };
        for (int c = 0; c < numCh; ++c)
        {
            if (ext) std::memcpy (det[c], sidechain->getReadPointer (juce::jmin (c, sidechain->getNumChannels() - 1)), (size_t) n * sizeof (float));
            else     std::memcpy (det[c], d[c], (size_t) n * sizeof (float));
        }
        if (scActive) scEq.process (det, numCh, n);
        if (listening)
            for (int c = 0; c < numCh; ++c) std::memcpy (listenBuf.getWritePointer (c), det[c], (size_t) n * sizeof (float));
        if (ms)
        {
            encodeMidSide (d[0], d[1], n);
            encodeMidSide (det[0], det[1], n);
        }
        detRead[0] = det[0];
        detRead[1] = det[1];
    }

    // ---- lookahead: the audio is late, the detector isn't (when delay == 0, processChannel only keeps ring warm)
    for (int c = 0; c < numCh; ++c) lookahead.processChannel (c, d[c], n);
    lookahead.advance (n);

    // ---- gain computer + ballistics (base rate), applied before the colour stage
    const float* detPtrs[2] = { detRead[first], count > 1 ? detRead[1] : nullptr };
    comp.computeGain (detPtrs, count, n);
    float grStrong = 0.0f, grSum = 0.0f;
    if (count == 2 && comp.wasLinkedMono())
    {
        float* x0 = d[0];
        float* x1 = d[1];
        const float* g = comp.getGainDb (0);
        const float* f = comp.getGain (0);
        Float4 vMin = four (0.0f), vMax = four (0.0f), vSum = four (0.0f);
        int i = 0;
        for (; i + 4 <= n; i += 4)
        {
            const Float4 vf = load4 (f + i);
            store4 (x0 + i, load4 (x0 + i) * vf);
            store4 (x1 + i, load4 (x1 + i) * vf);
            const Float4 vg = load4 (g + i);
            vMin = smaller (vMin, vg);
            vMax = larger (vMax, vg);
            vSum += vg;
        }
        const float lo = juce::jmin (juce::jmin (lane (vMin, 0), lane (vMin, 1)), juce::jmin (lane (vMin, 2), lane (vMin, 3)));
        const float hi = juce::jmax (juce::jmax (lane (vMax, 0), lane (vMax, 1)), juce::jmax (lane (vMax, 2), lane (vMax, 3)));
        grStrong = st::LevelHistory::strongerGain (lo, hi);
        grSum = lane (vSum, 0) + lane (vSum, 1) + lane (vSum, 2) + lane (vSum, 3);
        for (; i < n; ++i)
        {
            x0[i] *= f[i]; x1[i] *= f[i];
            grStrong = st::LevelHistory::strongerGain (grStrong, g[i]);
            grSum += g[i];
        }
        grSum *= 2.0f;
    }
    else
    {
        for (int k = 0; k < count; ++k)
        {
            float* x = d[first + k];
            const float* g = comp.getGainDb (k);
            const float* f = comp.getGain (k);
            Float4 vMin = four (0.0f), vMax = four (0.0f), vSum = four (0.0f);
            int i = 0;
            for (; i + 4 <= n; i += 4)
            {
                store4 (x + i, load4 (x + i) * load4 (f + i));
                const Float4 vg = load4 (g + i);
                vMin = smaller (vMin, vg);
                vMax = larger (vMax, vg);
                vSum += vg;
            }
            const float lo = juce::jmin (juce::jmin (lane (vMin, 0), lane (vMin, 1)), juce::jmin (lane (vMin, 2), lane (vMin, 3)));
            const float hi = juce::jmax (juce::jmax (lane (vMax, 0), lane (vMax, 1)), juce::jmax (lane (vMax, 2), lane (vMax, 3)));
            grStrong = st::LevelHistory::strongerGain (grStrong, st::LevelHistory::strongerGain (lo, hi));
            grSum += lane (vSum, 0) + lane (vSum, 1) + lane (vSum, 2) + lane (vSum, 3);
            for (; i < n; ++i)
            {
                x[i] *= f[i];
                grStrong = st::LevelHistory::strongerGain (grStrong, g[i]);
                grSum += g[i];
            }
        }
    }
    const float grMean = grSum / (float) (n * count);
    if (ms) decodeMidSide (d[0], d[1], n);

    // ---- oversampled colour: the style's harmonics + character drive (bypass oversampler completely at 1x)
    {
        const auto& info = getStyleInfo (settings.comp.style);
        const float colour = Compressor::colourAmount (settings.comp.style, grMean);
        if (quality == 0)
        {
            character.process (d, numCh, n, info.harmonics, lastColour, colour, settings.character, settings.drive);
        }
        else
        {
            juce::dsp::AudioBlock<float> block (d, (size_t) numCh, (size_t) n);
            auto up = oversampler.processUp (block);
            float* upPtrs[2] = { up.getChannelPointer (0), numCh > 1 ? up.getChannelPointer (1) : nullptr };
            character.process (upPtrs, numCh, (int) up.getNumSamples(), info.harmonics, lastColour, colour,
                               settings.character, settings.drive);
            oversampler.processDown (block);
        }
        lastColour = colour;
    }

    // ---- make-up, mix, output, listen, bypass (fused with outPeak)
    float outPeak = 0.0f;
    {
        const float* rw[2] = { raw.getReadPointer (0), numCh > 1 ? raw.getReadPointer (1) : nullptr };
        const float* ls[2] = { listenBuf.getReadPointer (0), numCh > 1 ? listenBuf.getReadPointer (1) : nullptr };
        if (anySmoothing)
        {
            auto finish = [] (float wet, float untouched, float ig, float mx, float og)
            {
                const float dry = untouched * ig;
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

    // ---- meters + history
    grDb.store (grStrong, std::memory_order_relaxed);
    detectorDb.store (comp.getDetectorDb(), std::memory_order_relaxed);
    frameIn = juce::jmax (frameIn, inPeak);
    frameOut = juce::jmax (frameOut, outPeak);
    frameGr = st::LevelHistory::strongerGain (frameGr, grStrong);
    frameDet = juce::jmax (frameDet, comp.getDetectorDb());
    frameCount += n;
    while (frameCount >= frameLength)
    {
        frameCount -= frameLength;
        history.push ({ st::dsp::gainToDb (frameIn, -120.0f), st::dsp::gainToDb (frameOut, -120.0f), frameGr, frameDet });
        frameIn = frameOut = frameGr = 0.0f;
        frameDet = -120.0f;
    }
}

} // namespace stcomp
