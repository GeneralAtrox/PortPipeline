"""Per-seat local pad scripts shared by the mandate runner and offline reloads.

Nearest existing: mp_mandate_drivers.py - owns process setup and evidence paths.
"""
import json
import runpy


def inputs(driver, count=2):
    game, r = driver.game, driver.route
    script = runpy.run_path(str(driver.root / r.script)) if r.script else {}
    if not 2 <= count <= r.max_seats:
        raise ValueError(f"{game} route supports 2 to {r.max_seats} seats")
    if game == "gigawing":
        return ("START@1568+12,START@1774+6,DOWN@1826+8,UP@1856+8,A@1890+10,DOWN@1978+8,A@2132+6,"
                "A@2460+6,A@2572+18,A@2598+12,A@2616+10,RIGHT@2714+14,LEFT@2742+14,UP@2748+12,"
                "A@2752+15,A@2860+20,A@3000+1700,RIGHT@3250+35,LEFT@3450+50",
                "START@3160+8,A@3260+12,A@3380+12,A@3480+12,A@3570+440,RIGHT@3820+28")
    if game == "soulcalibur":
        return ("START@320,A@380,START@450,DOWN@520,A@610,A@840,A@910,RIGHT@1000,A@1160,A@1330,"
                "A@1530,RIGHT@1780+35,X@1830,Y@1930,RIGHT@2000+50,X@2060",
                "UP@510,START@720,RIGHT@790,A@920,A@1050,LEFT@1790+35,X@1900,Y@2020")
    if game == "hydrothunder":
        return (script["story"](),
                "START@535+8,RIGHT@555+8,RIGHT@800+9,RIGHT@1110+9,A@1165+10,R@1350+4400,LEFT@1750+45",
                "LEFT@1110+10,A@1165+10,R@1350+4800", "A@1165+10,LEFT@1800+25")[:count]
    if game == "penpen":
        pads = [script["controls"](i + 1, count) for i in range(count)]
        if count == 3:
            pads[0] = pads[0].replace("A@1420", "DOWN@1360+5,A@1420")
        return pads
    if game == "speeddevils":
        return script["versus"](1), script["versus"](2)
    if game == "blastchamber":
        play = json.loads((driver.root / "port/chamber101.json").read_text())[-1]
        host = (play.split("A@1432")[0] + "RIGHT@1400+12,A@1432+12,START@1690+12,A@1774+12,"
                "RIGHT@2900+110,LEFT@3180+100,A@3250+15,UP@3400+120")
        return [host] + [f"DOWN@1120+6,A@1150+8,START@1502+9,{direction}@3150+90,A@3292+12"
                         for direction in ("LEFT", "UP", "DOWN")[:count-1]]
    if game == "saturnbomberman":
        host = (driver.root / ".work/join4/battle-input.txt").read_text().strip()
        confirm = ",".join(f"C@{t}+6" for t in range(7180, 9100, 90))
        return [host + "," + confirm] + [f"C@3993+6,C@4197+6,C@4617+6,{confirm},{direction}@9300+80"
                                        for direction in ("LEFT", "UP", "DOWN")[:count-1]]
    if game == "nhlhitz":
        ready = ",".join(f"A@{t}+3" for t in range(2710, 6500, 160))
        return script["START"] + ",A@2250+3,UP@2550+5," + ready, "A@2030+2,DOWN@2160+2," + ready
    if game in ("vigilante8", "dynamitecop"):
        buttons = script["versus" if game == "vigilante8" else "buttons"]
        return buttons(1), buttons(2)
    if game == "robopit":
        return tuple(",".join(p.removeprefix("P2.") for p in script["VS"] if p.startswith("P2.") == guest)
                     for guest in (False, True))
    if game == "mechassault":
        return script["HOST"], script["CLIENT"]
    if game == "phantom":
        # VS mode, pc10. The add-on drives the host to VS until the first press.
        return (",".join(f"A@{t}+2" for t in range(850, 2400, 60)),) * 2
    if game == "deathrow":
        # dr10, online auto-profile route through Single Match.
        host = [f"A@{t}+2" for t in range(150, 901, 50)]
        host.insert(8, "LEFT@535+4")
        return (",".join(host) + ",LEFT@920,START@960+2,A@1020+2,START@1100+2,A@1200+2,"
                "LSRIGHT@1330+40,LSUP@1410+50,A@1500+2,A@1600+2,A@1700+2",
                "RIGHT@535+4,A@550+2,RIGHT@620+4,A@650+2,A@890+2,A@940+2,A@1020+2,A@1110+2,"
                "A@1170+2,A@1230+2,A@1280+2,LSLEFT@1320+70,LSUP@1460+50,B@1540+3,LSRIGHT@1650+80")
    if game == "toycommander" and r.campaign:
        menu = "START@900,START@1200,A@1500,A@1800,A@2100,A@2400,A@2700,A@3000,DOWN@3400,DOWN@3500,A@3600,"
        # The guest boots once hosting is confirmed. Allow time for its own
        # boot and the LAN discovery reply before the host starts the room.
        return (menu + "A@3750,RIGHT@3900,RIGHT@4050,A@4200,A@4350,START@9400,START@10200,LSUP@8200+500,RT@8500+1100",
                menu + "DOWN@4050,A@4200,LSLEFT@8300+500,RT@8500+1000")
    if game == "toycommander":  # audit69, two-seat battle with the arena card
        return ("START@900,START@1200,A@1500,A@1800,A@2100,A@2400,A@2700,A@3000,DOWN@3400+6,"
                "A@3550+6,A@3900+6,A@4650+6,UP@5900+180", "A@3700+6,A@3950+6,LEFT@5950+100")
    if game == "powerstone2":  # online overhaul, direct net2 adventure
        return ("DOWN@850,DOWN@885,DOWN@920,A@1080,RIGHT@1310,A@1410,A@1490,START@1640,A@1800,A@2020,"
                "START@2230,A@2400,A@3100,A@3500,RIGHT@3950+80,B@3980,A@4100,RIGHT@4280+62,A@4350,"
                "X@4450,LEFT@4550+90,B@4590,A@4700",
                "UP@812,A@866,START@940,START@1250,DOWN@1360,A@1440,A@1510,LEFT@3920+62,B@3970,"
                "LEFT@4100+60,A@4170,DOWN@4280+50,B@4310,X@4350,A@4530,B@4580,LEFT@4690+72,B@4720,A@4880")
    if game == "spawn":  # The connected host now starts on the main menu.
        boot = "START@400+5,START@540+5,START@690+5,START@840+5,"
        menu = ",".join(f"UP@{t}+4" for t in range(1050, 1177, 18))
        return (boot + menu + ",A@1250+5,A@1400+5,A@1600+4,A@1890+4,A@2100+5,LEFT@2520+120,A@2710+6",
                boot + "DOWN@1050+4,DOWN@1130+4,A@1250+5,DOWN@1430+8,A@1445+8,A@1650+4,"
                "A@1900+5,A@2120+6,RIGHT@2540+80,A@2800+6")
    raise ValueError(f"No inputs for {game}")


def championship_inputs():
    return ("START@250+9,A@490+9,START@610+9,A@730+9,START@850+9,B@1050+10,B@1170+10,"
            "LEFT@1280+10,A@1410+10,A@1534+10,A@1820+10,START@1980+10,A@2270+10,LEFT@2410+10",
            "B@1560+20,RIGHT@2360+40")


def solo_input(driver):
    if driver.game == "toycommander" and driver.route.campaign:
        return ("START@900,START@1200,A@1500,A@1800,A@2100,A@2400,A@2700,A@3000,A@3600,"
                "A@3900,A@4200,A@4500,A@5100,A@5400,RT@8000+600")
    if driver.game == "penpen":
        return runpy.run_path(str(driver.root / "scripts/race_playback.py"))["INPUT"]
    if driver.game == "speeddevils":
        return ("START@250+9,A@490+9,START@610+9,A@730+9,START@850+9,B@1050+10,B@1170+10,"
                "LEFT@1280+10,A@1410+10,X@1510+40,A@1534+10,A@1820+10,START@1980+10,"
                "A@2270+10,START@2470+8")
    return inputs(driver)[0]
