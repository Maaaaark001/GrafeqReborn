#pragma once

#include "gq.hpp"

#include <utility>
#include <vector>

/* Points whose gcd() exceeds one lie on the rays t*(m,n) from the origin,
   with m, n coprime integers and t > 1: gcd(x,y) is the largest rational d
   with x/d and y/d integral, so it divides both coordinates and the largest
   such divisor is exactly the ray parameter.  Deciding gcd(x,y) > 1 over a
   box therefore only needs to know whether any of those rays meets it.  A
   direct scan over the primitive directions inside the box's radius is too
   slow to run inside interval evaluation, so the directions are sorted by
   angle once and a box is searched in its own narrow angular window. */
namespace rays {

using gq::Box;

struct Ray {
    int m = 0;
    int n = 0;
};

/* True only when the direction table is complete for the box (its radius
   does not exceed kMaxRayNorm) and no primitive ray meets it.  Callers use
   this as a proof: when it returns true, gcd(x,y) <= 1 everywhere in the
   box.  A false return means "not proven", never "a ray meets it". */
bool boxExcludesGcdRays(const Box &box);

/* Appends every primitive direction whose ray { t*(m,n) : t >= 1 } meets
   the box.  The list can be empty because the box really is ray-free or
   because its radius is beyond the table; use boxExcludesGcdRays() when
   the answer has to be a proof. */
void raysThrough(const Box &box, std::vector<Ray> &out);

/* The parameter range of t for which t*(m,n) lies in the box, intersected
   with [1, inf).  Returns false when the ray misses the box. */
bool rayInterval(const Box &box, int m, int n, double &t0, double &t1);

} // namespace rays
