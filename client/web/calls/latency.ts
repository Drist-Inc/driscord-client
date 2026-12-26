// RttHistory in core/call/pulse.cpp keeps missing measurements as gaps in
// time. LineChart.qml plots those at zero but the mean excludes them.
export function latencySummary(samples: readonly number[]) {
    const measured = samples.filter(value => value >= 0);
    const average = measured.length ? Math.trunc(measured.reduce((sum, value) => sum + value, 0) / measured.length) : -1;
    const maximum = Math.ceil(Math.max(50, ...measured) / 20) * 20;
    const points = samples.length < 2 ? "" : samples.map((value, i) => {
        const x = 384 * i / (samples.length - 1);
        const y = 56 * (1 - Math.max(0, value) / maximum);
        return x + "," + y;
    }).join(" ");
    return { average, last: samples.at(-1) ?? -1, maximum, points };
}
