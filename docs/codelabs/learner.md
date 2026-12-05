# Compare AI blocks with the Learner

*Train several AI blocks on labelled faults, compare them and use the best one.* About 6 minutes. Needs Python with the SignalLab SDK (Python → Set up in Studio).

> Generated from `examples/tutorials/04-learner.md`. In Studio the same tutorial runs step by step: Help → Tutorials, or the Learn section of the Start page. Each step highlights where to click, and **Do it for me** does the step.

Which detector suits your machine? The **Learner** trains several AI blocks on the same
labelled data, evaluates them on frames they did not see, and puts the one you pick into the
pipeline.

## 1. Open the fan_monitor example

On the **Start** page, click **fan_monitor**. The Learner uses the pipeline's feature vector
(`features.out`) as the input of the AI blocks.

## 2. Open the Learner

Open the **Learner** page.

## 3. Choose the labelled data

Under **Labelled data**, the preset *simulated fan faults* lists segments for three states,
healthy, imbalance and bearing defect, at normal and at protective fan speed, each produced by
the simulated board. Recording ranges can be added too, e.g. from the NASA IMS bearing data
(docs/REAL_DATA.md).

Each segment is split in time: the first 70 % trains, the last 30 % tests.

## 4. Choose the AI blocks

Tick **fault_classifier**, **isolation_forest** and **pca_monitor**. The classifier learns the
fault classes; the two detectors learn only what healthy looks like and score how far a frame is
from it.

## 5. Train and compare

Click **Train and compare**. Every block is trained in Python and evaluated in the C++ engine
on the test frames. This takes about a minute.

## 6. Read the results

The table shows, per block:

- accuracy and macro-F1 for classifiers
- AUC and the alarm threshold for detectors
- the largest Python/C++ difference

The **Confusion matrix**, **Feature space** and **Feature ranking** tabs show where a block
errs and which features separate the states.

## 7. Use the best block in the pipeline

Select a row and click **Use in pipeline**. The block is added after `features` with the model
the Learner trained, ready to run and to deploy.

