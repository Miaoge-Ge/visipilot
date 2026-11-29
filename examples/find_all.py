# Every match of icon.png, sorted by score.
for match in find_all("icon.png"):
    print(match.score, match.rect)
