#!/usr/bin/env python3
# Copyright (c) 2026-present The BNG developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Shared plot styling for the GIP-0003 model notebooks.

One validated categorical palette, one place to change it. Slots are assigned in
fixed order and never cycled; series identity is always carried by a legend or a
direct label as well as by colour, and every figure that matters is accompanied
by a printed table so the numbers are readable without the colours.
"""

from __future__ import annotations

import numpy as np
import matplotlib as mpl
import matplotlib.pyplot as plt

__all__ = [
    "SURFACE",
    "INK",
    "INK_2",
    "INK_MUTED",
    "GRID",
    "BAND",
    "INACTIVE",
    "SERIES",
    "SEQ",
    "DIVERGING",
    "setup",
    "fig",
    "finish",
    "downsample",
    "shade_memory_weeks",
    "log_ticks",
    "table",
]

SURFACE = "#fcfcfb"
INK = "#0b0b0b"
INK_2 = "#52514e"
INK_MUTED = "#8a8880"
GRID = "#e6e5e1"
BAND = "#f0efec"  # neutral midpoint / recessive shading
INACTIVE = "#cfcec7"  # a mark that is present but out of play (evicted, disabled)

#: Categorical slots, in fixed assignment order (light-mode steps).
SERIES = {
    "blue": "#2a78d6",
    "orange": "#eb6834",
    "aqua": "#1baf7a",
    "yellow": "#eda100",
    "magenta": "#e87ba4",
    "green": "#008300",
    "violet": "#4a3aa7",
    "red": "#e34948",
}
SLOTS = list(SERIES.values())

#: Ordinal ramp (one hue, light -> dark); nothing lighter than step 250 on a
#: light surface, so every step keeps 2:1 against it.
SEQ = ["#86b6ef", "#5598e7", "#2a78d6", "#1c5cab", "#104281"]

#: Diverging: warm/cool poles with a neutral gray midpoint.
DIVERGING = {"neg": SERIES["red"], "mid": BAND, "pos": SERIES["blue"]}


def setup() -> None:
    """Apply the house style. Call once per notebook."""
    mpl.rcParams.update(
        {
            "figure.dpi": 110,
            "savefig.dpi": 110,
            "figure.facecolor": SURFACE,
            "axes.facecolor": SURFACE,
            "savefig.facecolor": SURFACE,
            "font.size": 9,
            "font.family": "sans-serif",
            "text.color": INK,
            "axes.labelcolor": INK_2,
            "axes.edgecolor": GRID,
            "axes.linewidth": 0.8,
            "axes.titlesize": 10.5,
            "axes.titleweight": "600",
            "axes.titlecolor": INK,
            "axes.titlelocation": "left",
            "axes.titlepad": 9,
            "axes.grid": True,
            "axes.axisbelow": True,
            "grid.color": GRID,
            "grid.linewidth": 0.7,
            "xtick.color": INK_MUTED,
            "ytick.color": INK_MUTED,
            "xtick.labelcolor": INK_2,
            "ytick.labelcolor": INK_2,
            "xtick.direction": "out",
            "ytick.direction": "out",
            "lines.linewidth": 1.8,
            "lines.markersize": 4.5,
            "lines.solid_capstyle": "round",
            "legend.frameon": False,
            "legend.fontsize": 8.5,
            "legend.labelcolor": INK_2,
            "legend.handlelength": 1.6,
            "figure.constrained_layout.use": True,
        }
    )


def fig(nrows: int = 1, ncols: int = 1, width: float = 9.0, height: float = 3.4, **kw):
    """A figure with the spines that carry no information already removed."""
    f, axes = plt.subplots(nrows, ncols, figsize=(width, height), **kw)
    for ax in np.atleast_1d(np.asarray(axes)).ravel():
        ax.spines["top"].set_visible(False)
        ax.spines["right"].set_visible(False)
        ax.spines["left"].set_color(GRID)
        ax.spines["bottom"].set_color(GRID)
    return f, axes


def finish(ax, title: str | None = None, subtitle: str | None = None,
           xlabel: str | None = None, ylabel: str | None = None,
           legend: bool | str = "auto", **legend_kw):
    """Title/labels/legend in one call.

    `legend="auto"` shows a legend only when there are two or more labelled
    series — a single series is named by the title and needs no legend box.
    """
    if title:
        ax.set_title(title if not subtitle else f"{title}\n{subtitle}", loc="left")
        if subtitle:
            ax.title.set_color(INK)
    if xlabel:
        ax.set_xlabel(xlabel)
    if ylabel:
        ax.set_ylabel(ylabel)
    handles, labels = ax.get_legend_handles_labels()
    show = len(labels) >= 2 if legend == "auto" else bool(legend)
    if show and labels:
        ax.legend(**{"loc": "best", **legend_kw})
    return ax


def downsample(*arrays, n: int = 2500):
    """Thin long chains for plotting without changing their shape."""
    length = len(arrays[0])
    if length <= n:
        return arrays if len(arrays) > 1 else arrays[0]
    idx = np.linspace(0, length - 1, n).astype(int)
    out = tuple(np.asarray(a)[idx] for a in arrays)
    return out if len(out) > 1 else out[0]


def shade_memory_weeks(ax, weeks_from, weeks_to, label: bool = False):
    """Recessive bands over the odd (memory-adjustment) weeks.

    Say so in the subtitle rather than the legend by default — the bands are
    context for every series, not a series of their own.
    """
    first = int(np.floor(weeks_from))
    drawn = False
    for w in range(first, int(np.ceil(weeks_to)) + 1):
        if w % 2 == 1:
            ax.axvspan(
                max(w, weeks_from),
                min(w + 1, weeks_to),
                color=BAND,
                lw=0,
                zorder=0,
                label=("memory week" if (label and not drawn) else None),
            )
            drawn = True
    return ax


def log_ticks(ax, ticks, labels, axis: str = "x"):
    """Fixed ticks on a log axis, with matplotlib's minor decade labels removed."""
    a = ax.xaxis if axis == "x" else ax.yaxis
    a.set_minor_locator(mpl.ticker.NullLocator())
    a.set_minor_formatter(mpl.ticker.NullFormatter())
    a.set_major_locator(mpl.ticker.FixedLocator(ticks))
    a.set_major_formatter(mpl.ticker.FixedFormatter(labels))
    return ax


def table(headers, rows, widths=None) -> None:
    """Print a plain-text table — the accessible companion to every figure."""
    cols = len(headers)
    widths = widths or [max(len(str(headers[i])), *(len(str(r[i])) for r in rows)) for i in range(cols)]
    line = "  ".join(str(headers[i]).ljust(widths[i]) for i in range(cols))
    print(line)
    print("  ".join("-" * widths[i] for i in range(cols)))
    for r in rows:
        print("  ".join(str(r[i]).ljust(widths[i]) for i in range(cols)))
