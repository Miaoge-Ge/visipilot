try:
    value = int("x")
except ValueError, error:
    print error
except (TypeError, KeyError), error:
    print error
