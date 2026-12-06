# Design a filter on a recording

*Look at a recorded fault, design a band-pass filter for it and add it to the pipeline.* About 5 minutes.

> Generated from `examples/tutorials/02-filter-design.md`. In Studio the same tutorial runs step by step: Help → Tutorials, or the Learn section of the Start page. Each step highlights where to click, and **Do it for me** does the step.

A worn bearing shows up as short impacts that excite the structure at high frequencies. You
will find that band in a recording and design a filter that keeps it.

## 1. Open the fan_monitor example

On the **Start** page, click **fan_monitor**. Studio opens the predictive-maintenance pipeline
together with a recording of a fan whose bearing wears out (`fan_bearing_wear.csv`).

## 2. Look at the recording

Open the **Workspace**. It shows the signal, its spectrogram and the spectrum of the visible
part. Zoom into the time plot: the statistics and the spectrum follow the visible range.

Late in the recording, energy appears between about 800 and 1500 Hz: the bearing's impacts
ringing the structure.

## 3. Open Filter design

The **Filter design** page designs Butterworth (IIR) and FIR filters and shows their response
and their effect on the recording at once.

## 4. Design a band-pass filter

Under **Filter**, choose **bandpass**, and set the band to **800–1500 Hz**. Keep the
Butterworth implementation with order 4.

## 5. Check the response

The plots update as you type:

- **Magnitude** and **phase**: the response of the filter you designed
- **Time** and **spectrum**: the recording before and after the filter

The filtered signal keeps the impacts and drops the rotation frequency and its harmonics.
The coefficients are computed by the same code that runs in the engine on QNX.

## 6. Add it to the pipeline

Click **Add to pipeline**. The filter becomes a block after the selected one. Selecting a
filter block in the pipeline and clicking **Edit selected filter** brings it back here.

## 7. See the new block

On the **Pipeline** page the new block is selected. **Inputs** shows what it reads; any block
that should use the filtered signal gets it as its input.

The `env` block of this example uses the same band for its envelope spectrum: that is how the
pipeline finds the bearing defect frequency (3.52 times the shaft speed).

