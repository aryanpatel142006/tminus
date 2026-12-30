# Earnings per share arrive two bars after the day they describe.
input eps delay 2
surprise = lag(eps, 2) - lag(eps, 65)
signal drift = rank(surprise / std(close, 20)) - 0.5
