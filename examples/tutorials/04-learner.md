---
format: signallab.tutorial/1
id: learner
title: Compare AI blocks with the Learner
summary: Train several AI blocks on labelled faults, compare them and use the best one
minutes: 6
requires: python
---

Which detector suits your machine? The **Learner** trains several AI blocks on the same
labelled data, evaluates them on frames they did not see, and puts the one you pick into the
pipeline.

## Open the fan_monitor example
target: button:fan_monitor | nav:Start
when: example fan_monitor
do: example fan_monitor.slpipe.json

On the **Start** page, click **fan_monitor**. The Learner uses the pipeline's feature vector
(`features.out`) as the input of the AI blocks.

## Open the Learner
target: nav:Learner
when: page Learner
do: page Learner

Open the **Learner** page.

## Choose the labelled data
target: box:Labelled data
when: manual
do: learner preset 0; learner features features.out; learner frames 40

Under **Labelled data**, the preset *simulated fan faults* lists segments for three states,
healthy, imbalance and bearing defect, at normal and at protective fan speed, each produced by
the simulated board. Recording ranges can be added too, e.g. from the NASA IMS bearing data
(docs/REAL_DATA.md).

Each segment is split in time: the first 70 % trains, the last 30 % tests.

## Choose the AI blocks
target: box:AI blocks to compare
when: manual
do: learner models fault_classifier.slblock.py,isolation_forest.slblock.py,pca_monitor.slblock.py

Tick **fault_classifier**, **isolation_forest** and **pca_monitor**. The classifier learns the
fault classes; the two detectors learn only what healthy looks like and score how far a frame is
from it.

## Train and compare
target: button:Train and compare
when: learner
do: learner run

Click **Train and compare**. Every block is trained in Python and evaluated in the C++ engine
on the test frames. This takes about a minute.

## Read the results
target: box:Results on the test frames
when: manual
do: page Learner

The table shows, per block:

- accuracy and macro-F1 for classifiers
- AUC and the alarm threshold for detectors
- the largest Python/C++ difference

The **Confusion matrix**, **Feature space** and **Feature ranking** tabs show where a block
errs and which features separate the states.

## Use the best block in the pipeline
target: button:Use in pipeline
when: used
do: learner use

Select a row and click **Use in pipeline**. The block is added after `features` with the model
the Learner trained, ready to run and to deploy.
