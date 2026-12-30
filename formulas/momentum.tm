# Recent winners, scaled by how much they move, ranked against each other.
ret = close / lag(close, 1) - 1
signal momentum = rank(mean(ret, 20) / std(ret, 60))
label next_week = lead(close, 5) / close - 1
