# One of everything, mostly for testing.
input close, high, low adjusted
ret = returns(close, 1)
trend = ema(ret, 12) - ema(ret, 26)
turn = volume / mean(volume, 20)
range = (max(high, 14) - close) / (max(high, 14) - min(low, 14))
signal a = demean(zscore(trend, 40)) + scale(corr(ret, turn, 15))
signal b = if range > 0.8 and turn > 1 then -ts_rank(close, 10) else wma(ret, 5) * 10
signal c = fill(median(turn, 9), 1) + argmax(high, 20) / 20 - log(larger(turn, 0.01)) + cov(ret, turn, 8)
