"""Mould risk of a room, judged from its humidity over the last 24 hours.

Mould needs a damp surface for a long time, not a short peak after a shower.
So the measure is for how many of the last 24 hours the room's air was at or
above 70 % and 80 % relative humidity:

    very high   12 h or more at 80 % or more
    high        12 h or more at 70 % or more, or 6 h or more at 80 % or more
    raised      3 h or more at 70 % or more
    low         less than that

The sensor measures the air in the room. On a cold wall, behind furniture or
at a window the air is cooler and so more humid than that, which is why 70 %
in the room already counts. It is an indication of where to look, not a
measurement of mould.
"""

NEED_HOURS = 6           # less history than this: no verdict yet
LEVELS = ["low", "raised", "high", "very high"]


def mould_risk(points, step):
    """points: [[time, mean humidity, ...], ...] of the last 24 h, one per `step` seconds.

    Returns {"level": one of LEVELS or None, "hours70", "hours80", "covered"}; the
    hours are rounded to halves. level is None while there is too little history.
    """
    per_point = step / 3600.0
    covered = len(points) * per_point
    hours70 = sum(1 for p in points if p[1] >= 70) * per_point
    hours80 = sum(1 for p in points if p[1] >= 80) * per_point
    if covered < NEED_HOURS:
        level = None
    elif hours80 >= 12:
        level = "very high"
    elif hours70 >= 12 or hours80 >= 6:
        level = "high"
    elif hours70 >= 3:
        level = "raised"
    else:
        level = "low"
    half = lambda h: round(h * 2) / 2   # noqa: E731
    return {"level": level, "hours70": half(hours70), "hours80": half(hours80), "covered": half(covered)}


def describe(risk):
    """The reason in words, for the page and for an alert."""
    if risk["level"] is None:
        return "needs %d h of values, has %g h" % (NEED_HOURS, risk["covered"])
    if risk["level"] == "very high" or (risk["level"] == "high" and risk["hours70"] < 12):
        return "%g h of the last 24 at 80 %% humidity or more" % risk["hours80"]
    return "%g h of the last 24 at 70 %% humidity or more" % risk["hours70"]
