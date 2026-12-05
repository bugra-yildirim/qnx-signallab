---
format: signallab.tutorial/1
id: filter-design
title: Design a filter on a recording
summary: Look at a recorded fault, design a band-pass filter for it and add it to the pipeline
minutes: 5
---

A worn bearing shows up as short impacts that excite the structure at high frequencies. You
will find that band in a recording and design a filter that keeps it.

## Open the fan_monitor example
target: button:fan_monitor | nav:Start
when: example fan_monitor
do: example fan_monitor.slpipe.json

On the **Start** page, click **fan_monitor**. Studio opens the predictive-maintenance pipeline
together with a recording of a fan whose bearing wears out (`fan_bearing_wear.csv`).

## Look at the recording
target: nav:Workspace
when: page Workspace
do: page Workspace

Open the **Workspace**. It shows the signal, its spectrogram and the spectrum of the visible
part. Zoom into the time plot: the statistics and the spectrum follow the visible range.

Late in the recording, energy appears between about 800 and 1500 Hz: the bearing's impacts
ringing the structure.

## Open Filter design
target: nav:Filter design
when: page Filters
do: page Filters

The **Filter design** page designs Butterworth (IIR) and FIR filters and shows their response
and their effect on the recording at once.

## Design a band-pass filter
target: box:Filter
when: filter bandpass
do: filter bandpass 800 1500

Under **Filter**, choose **bandpass**, and set the band to **800–1500 Hz**. Keep the
Butterworth implementation with order 4.

## Check the response
target: page
when: manual
do: page Filters

The plots update as you type:

- **Magnitude** and **phase**: the response of the filter you designed
- **Time** and **spectrum**: the recording before and after the filter

The filtered signal keeps the impacts and drops the rotation frequency and its harmonics.
The coefficients are computed by the same code that runs in the engine on QNX.

## Add it to the pipeline
target: button:Add to pipeline
when: added filter.butterworth
do: filteradd

Click **Add to pipeline**. The filter becomes a block after the selected one. Selecting a
filter block in the pipeline and clicking **Edit selected filter** brings it back here.

## See the new block
target: nav:Pipeline
when: page Pipeline
do: page Pipeline

On the **Pipeline** page the new block is selected. **Inputs** shows what it reads; any block
that should use the filtered signal gets it as its input.

The `env` block of this example uses the same band for its envelope spectrum: that is how the
pipeline finds the bearing defect frequency (3.52 times the shaft speed).
