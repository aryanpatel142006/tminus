export const EXAMPLES = [
  {
    name: 'Peeks at tomorrow',
    source: `# Always buys just before the price goes up. Why?
trend = mean(close, 20)
signal genius = lead(trend, 5) / trend - 1
`,
  },
  {
    name: 'Momentum',
    source: `# Recent winners, scaled by how much they move,
# ranked against the other stocks.
ret = close / lag(close, 1) - 1
signal momentum = rank(mean(ret, 20) / std(ret, 60))
`,
  },
  {
    name: 'Decided at the open',
    source: `# This one trades at the open, but it already
# uses the price the day will close at.
gap = open / close - 1
signal at open fade_gap = -cs_zscore(gap)
`,
  },
  {
    name: 'Late earnings',
    source: `# Earnings arrive two bars after the day they describe.
input eps delay 2
surprise = eps - lag(eps, 63)
signal drift = rank(surprise) - 0.5
`,
  },
  {
    name: 'Adjusted prices',
    source: `# When a stock splits, its old prices are rewritten.
# So a rule about the price level uses the future.
input close adjusted
signal cheap = if close < 20 then 1 else 0
`,
  },
  {
    name: 'Something to predict',
    source: `# A label may use the future, because it is the thing
# to predict. It arrives late, and no signal can use it.
label next_week = lead(close, 5) / close - 1
signal reversal = -zscore(close, 10)
`,
  },
];
