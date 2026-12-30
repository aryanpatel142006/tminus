# Decided at the open, so today's close cannot be used.
gap = open / lag(close, 1) - 1
noise = std(lag(close / open - 1, 1), 20)
signal at open fade_gap = -cs_zscore(gap / noise)
