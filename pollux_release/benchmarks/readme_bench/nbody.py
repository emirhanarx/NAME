import math

PI = 3.141592653589793
SOLAR_MASS = 4.0 * PI * PI
DAYS_PER_YEAR = 365.24

def advance(bodies, dt):
    n = len(bodies)
    i = 0
    while i < n:
        bi = bodies[i]
        j = i + 1
        while j < n:
            bj = bodies[j]
            dx = bi[0] - bj[0]
            dy = bi[1] - bj[1]
            dz = bi[2] - bj[2]
            dist2 = dx*dx + dy*dy + dz*dz
            mag = dt / (dist2 * math.sqrt(dist2))
            bi[3] = bi[3] - dx * bj[6] * mag
            bi[4] = bi[4] - dy * bj[6] * mag
            bi[5] = bi[5] - dz * bj[6] * mag
            bj[3] = bj[3] + dx * bi[6] * mag
            bj[4] = bj[4] + dy * bi[6] * mag
            bj[5] = bj[5] + dz * bi[6] * mag
            j += 1
        bi[0] = bi[0] + dt * bi[3]
        bi[1] = bi[1] + dt * bi[4]
        bi[2] = bi[2] + dt * bi[5]
        i += 1

def energy(bodies):
    e = 0.0
    n = len(bodies)
    i = 0
    while i < n:
        bi = bodies[i]
        e = e + 0.5 * bi[6] * (bi[3]*bi[3] + bi[4]*bi[4] + bi[5]*bi[5])
        j = i + 1
        while j < n:
            bj = bodies[j]
            dx = bi[0] - bj[0]
            dy = bi[1] - bj[1]
            dz = bi[2] - bj[2]
            dist = math.sqrt(dx*dx + dy*dy + dz*dz)
            e = e - (bi[6] * bj[6]) / dist
            j += 1
        i += 1
    return e

bodies = [
    [0.0, 0.0, 0.0, 0.0, 0.0, 0.0, SOLAR_MASS],
    [4.84143144246472090, -1.16032004402742839, -0.103622044471843992,
     0.00166007664274403694*DAYS_PER_YEAR, 0.00769901118419740425*DAYS_PER_YEAR,
     -0.0000690460016972063023*DAYS_PER_YEAR, 0.000954791938424326609*SOLAR_MASS],
    [8.34336671824457987, 4.12479856412430479, -0.403523417114321381,
     -0.00276742510726862411*DAYS_PER_YEAR, 0.00499852801234917238*DAYS_PER_YEAR,
     0.0000230417297573763929*DAYS_PER_YEAR, 0.000285885980666130812*SOLAR_MASS],
    [12.8943695621391310, -15.1111514016986312, -0.223307578892655734,
     0.00296460137564761618*DAYS_PER_YEAR, 0.00237847173959480950*DAYS_PER_YEAR,
     -0.0000296589568540237556*DAYS_PER_YEAR, 0.0000436624404335156298*SOLAR_MASS],
    [15.3796971148509165, -25.9193146099879641, 0.179258772950371181,
     0.00268067772490389322*DAYS_PER_YEAR, 0.00162824170038242295*DAYS_PER_YEAR,
     -0.0000951592254519715870*DAYS_PER_YEAR, 0.0000515138902046611451*SOLAR_MASS]
]
N = 1000
print(energy(bodies))
i = 0
while i < N:
    advance(bodies, 0.01)
    i += 1
print(energy(bodies))
