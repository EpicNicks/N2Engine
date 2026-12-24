// How entities find their way past each other (docs/entities.html#steering). Everything is plain arithmetic and square roots,
// which are the same on every machine, and every loop goes in the order of the store.

#include "engine/ecs/Steering.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <optional>
#include <utility>

#include <math/DeterministicMath.hpp>

#include "engine/ecs/Entities.hpp"

namespace N2Engine::ECS
{
    ComponentDesc Body::Describe()
    {
        return {.name = "Body", .fields = {{"radius", FieldKind::Float, 0}}};
    }

    ComponentDesc Steering::Describe()
    {
        return {.name = "Steering",
                .fields = {{"speed", FieldKind::Float, offsetof(Steering, speed)},
                           {"acceleration", FieldKind::Float, offsetof(Steering, acceleration)},
                           {"spacing", FieldKind::Float, offsetof(Steering, spacing)},
                           {"lookAhead", FieldKind::Float, offsetof(Steering, lookAhead)},
                           {"turnSpeed", FieldKind::Float, offsetof(Steering, turnSpeed)},
                           {"plane", FieldKind::Int, offsetof(Steering, plane)}}};
    }

    ComponentDesc Seek::Describe()
    {
        return {.name = "Seek",
                .fields = {{"target", FieldKind::Vector3, offsetof(Seek, target)},
                           {"entity", FieldKind::Entity, offsetof(Seek, entity)},
                           {"slowingDistance", FieldKind::Float, offsetof(Seek, slowingDistance)},
                           {"stoppingDistance", FieldKind::Float, offsetof(Seek, stoppingDistance)}}};
    }

    ComponentDesc Flee::Describe()
    {
        return {.name = "Flee",
                .fields = {{"from", FieldKind::Vector3, offsetof(Flee, from)},
                           {"entity", FieldKind::Entity, offsetof(Flee, entity)},
                           {"distance", FieldKind::Float, offsetof(Flee, distance)}}};
    }

    namespace
    {
        struct Flat
        {
            float x = 0.0f, y = 0.0f;
        };
        Flat operator+(const Flat &a, const Flat &b) { return {a.x + b.x, a.y + b.y}; }
        Flat operator-(const Flat &a, const Flat &b) { return {a.x - b.x, a.y - b.y}; }
        Flat operator*(const float s, const Flat &a) { return {s * a.x, s * a.y}; }
        float Dot(const Flat &a, const Flat &b) { return a.x * b.x + a.y * b.y; }
        /// Above 0 when b points to the left of a
        float Cross(const Flat &a, const Flat &b) { return a.x * b.y - a.y * b.x; }
        float Length(const Flat &a) { return std::sqrt(Dot(a, a)); }

        SteerPoint PointOf(const Position &p) { return {p.x, p.y, p.z}; }
        SteerPoint PointOf(const Velocity &v) { return {v.x, v.y, v.z}; }
        SteerPoint Minus(const SteerPoint &a, const SteerPoint &b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
        float Length(const SteerPoint &a) { return std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z); }

        /// The two coordinates in the plane. Space is sorted by x and z.
        Flat InPlane(const SteerPoint &p, const SteerPlane plane)
        {
            return {p.x, plane == SteerPlane::Picture ? p.y : p.z};
        }
        /// The one across it
        float Across(const SteerPoint &p, const SteerPlane plane) { return plane == SteerPlane::Picture ? p.z : p.y; }

        SteerPlane PlaneOf(const std::int32_t number)
        {
            return number == 1 ? SteerPlane::Picture : number == 2 ? SteerPlane::Space : SteerPlane::Ground;
        }

        /// Without its part across the plane
        SteerPoint Along(const SteerPoint &p, const SteerPlane plane)
        {
            return {p.x, plane == SteerPlane::Ground ? 0.0f : p.y, plane == SteerPlane::Picture ? 0.0f : p.z};
        }

        /// A finite number from 0 on: a component is whatever a script wrote
        float Positive(const float value) { return value > 0.0f && value < 1.0e6f ? value : value >= 1.0e6f ? 1.0e6f : 0.0f; }
        bool IsFinite(const SteerPoint &p) { return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z); }

        /// How much of its speed one that meets another would rather have to one side. Tried on 2 to 60 that cross a circle and on
        /// two streams that meet, looking 0.5 to 2 seconds ahead: with 0.05 some of them stood for ever, and more is no faster.
        constexpr float kAside = 0.2f;

        /// The velocities to the left of a line are the ones allowed
        struct Border
        {
            Flat point;
            Flat direction; ///< of length 1
        };

        /**
         * Optimal reciprocal collision avoidance: Jur van den Berg, Stephen J. Guy, Ming Lin and Dinesh Manocha, "Reciprocal
         * n-body collision avoidance" (2011). Each neighbour rules out half of all velocities, those that would bring the two
         * together within `seconds`; what is left is searched for the velocity nearest to the wanted one.
         */
        Border BorderOf(const Flat &apart, const Flat &velocity, const Flat &others, const float radius, const float seconds,
                        const float touching, const float share, const bool first)
        {
            const Flat relative = velocity - others;
            const float squared = Dot(apart, apart);
            const float radiusSquared = radius * radius;
            const bool overlap = squared <= radiusSquared;
            // Those that overlap already come apart within `touching` seconds
            const float inverse = 1.0f / (overlap ? touching : seconds);
            const Flat w = relative - inverse * apart;
            const float along = Dot(w, apart);
            Border border;
            Flat change;
            if (overlap || (along < 0.0f && along * along > radiusSquared * Dot(w, w)))
            {
                // Nearest to the round end of the cone
                const float length = Length(w);
                const Flat out = length > 1.0e-6f ? (1.0f / length) * w : Flat{first ? 1.0f : -1.0f, 0.0f};
                border.direction = {out.y, -out.x};
                change = (radius * inverse - length) * out;
            }
            else
            {
                const float leg = std::sqrt(squared - radiusSquared);
                if (Cross(apart, w) > 0.0f)
                {
                    border.direction = (1.0f / squared) * Flat{apart.x * leg - apart.y * radius, apart.x * radius + apart.y * leg};
                }
                else
                {
                    border.direction = (-1.0f / squared) * Flat{apart.x * leg + apart.y * radius, -apart.x * radius + apart.y * leg};
                }
                change = Dot(relative, border.direction) * border.direction - relative;
            }
            border.point = velocity + share * change;
            return border;
        }

        /// The best allowed velocity on border `index`, within `speed` and the borders before it. False when there is none.
        /// `far`: `wanted` is a direction, and the best is the farthest that way.
        bool OnBorder(const std::span<const Border> borders, const std::size_t index, const float speed, const Flat &wanted,
                      const bool far, Flat &result)
        {
            const Border &line = borders[index];
            const float middle = Dot(line.point, line.direction);
            const float inside = middle * middle + speed * speed - Dot(line.point, line.point);
            if (inside < 0.0f)
            {
                return false;
            }
            const float half = std::sqrt(inside);
            float from = -middle - half;
            float to = -middle + half;
            for (std::size_t i = 0; i < index; ++i)
            {
                const float across = Cross(line.direction, borders[i].direction);
                const float beyond = Cross(borders[i].direction, line.point - borders[i].point);
                if (std::fabs(across) <= 1.0e-5f)
                {
                    if (beyond < 0.0f)
                    {
                        return false;
                    }
                    continue;
                }
                const float at = beyond / across;
                if (across >= 0.0f)
                {
                    to = std::min(to, at);
                }
                else
                {
                    from = std::max(from, at);
                }
                if (from > to)
                {
                    return false;
                }
            }
            const float at = far ? (Dot(wanted, line.direction) > 0.0f ? to : from)
                                 : std::clamp(Dot(line.direction, wanted - line.point), from, to);
            result = line.point + at * line.direction;
            return true;
        }

        /// Returns the number of borders it managed, all of them when the result is allowed by every one
        std::size_t WithinBorders(const std::span<const Border> borders, const float speed, const Flat &wanted, const bool far,
                                  Flat &result)
        {
            const float length = Length(wanted);
            result = far ? speed * wanted : length > speed ? (speed / length) * wanted : wanted;
            for (std::size_t i = 0; i < borders.size(); ++i)
            {
                if (Cross(borders[i].direction, borders[i].point - result) > 0.0f)
                {
                    const Flat before = result;
                    if (!OnBorder(borders, i, speed, wanted, far, result))
                    {
                        result = before;
                        return i;
                    }
                }
            }
            return borders.size();
        }

        /// Too crowded for all of them: the velocity that breaks the worst one least
        void LeastBad(const std::span<const Border> borders, const std::size_t begin, const float speed, Flat &result)
        {
            float worst = 0.0f;
            std::array<Border, SteerField::kMost> projected;
            for (std::size_t i = begin; i < borders.size(); ++i)
            {
                if (Cross(borders[i].direction, borders[i].point - result) <= worst)
                {
                    continue;
                }
                std::size_t count = 0;
                for (std::size_t j = 0; j < i; ++j)
                {
                    Border border;
                    const float across = Cross(borders[i].direction, borders[j].direction);
                    if (std::fabs(across) <= 1.0e-5f)
                    {
                        if (Dot(borders[i].direction, borders[j].direction) > 0.0f)
                        {
                            continue;
                        }
                        border.point = 0.5f * (borders[i].point + borders[j].point);
                    }
                    else
                    {
                        border.point = borders[i].point +
                                       (Cross(borders[j].direction, borders[i].point - borders[j].point) / across) *
                                           borders[i].direction;
                    }
                    const Flat direction = borders[j].direction - borders[i].direction;
                    const float length = Length(direction);
                    if (!(length > 1.0e-6f))
                    {
                        continue;
                    }
                    border.direction = (1.0f / length) * direction;
                    projected[count++] = border;
                }
                const Flat before = result;
                const std::span<const Border> lines(projected.data(), count);
                if (WithinBorders(lines, speed, {-borders[i].direction.y, borders[i].direction.x}, true, result) < count)
                {
                    result = before; // only by rounding: it is as good as it gets
                }
                worst = Cross(borders[i].direction, borders[i].point - result);
            }
        }
    }

    // ===== SteerField =====

    void SteerField::Clear()
    {
        _bodies.clear();
        _starts.clear();
        _inCells.clear();
        _large.clear();
    }

    void SteerField::Add(const SteerNeighbour &body)
    {
        if (IsFinite(body.position) && IsFinite(body.velocity))
        {
            _bodies.push_back(body);
            _bodies.back().radius = Positive(body.radius);
        }
    }

    std::int32_t SteerField::CellOf(const float value) const
    {
        return static_cast<std::int32_t>(std::clamp(std::floor(value / _cell), -1.0e9f, 1.0e9f));
    }

    std::size_t SteerField::BucketOf(const std::int32_t column, const std::int32_t row) const
    {
        const std::uint32_t mixed = static_cast<std::uint32_t>(column) * 73856093u ^ static_cast<std::uint32_t>(row) * 19349663u;
        return (mixed ^ mixed >> 15) & (_starts.size() - 2);
    }

    void SteerField::Sort(const SteerPlane plane, const float reach)
    {
        _plane = plane;
        double sum = 0.0;
        for (const SteerNeighbour &body : _bodies)
        {
            sum += body.radius;
        }
        // About four of average size in a cell, and no search wider than nine cells
        const float mean = _bodies.empty() ? 0.0f : static_cast<float>(sum / static_cast<double>(_bodies.size()));
        _cell = std::max({4.0f * mean, reach / 4.0f, 1.0e-3f});
        _widest = 0.0f;
        _large.clear();
        _cells.assign(_bodies.size(), {});
        _bounds = {std::numeric_limits<std::int32_t>::max(), std::numeric_limits<std::int32_t>::min(),
                   std::numeric_limits<std::int32_t>::max(), std::numeric_limits<std::int32_t>::min()};

        std::size_t buckets = 1;
        while (buckets < _bodies.size())
        {
            buckets *= 2;
        }
        _starts.assign(buckets + 1, 0);
        const auto isLarge = [this](const SteerNeighbour &body) { return body.radius > _cell; };
        for (std::size_t i = 0; i < _bodies.size(); ++i)
        {
            if (isLarge(_bodies[i]))
            {
                _large.push_back(static_cast<std::uint32_t>(i));
                continue;
            }
            const Flat at = InPlane(_bodies[i].position, plane);
            _cells[i] = {CellOf(at.x), CellOf(at.y)};
            _bounds = {std::min(_bounds[0], _cells[i][0]), std::max(_bounds[1], _cells[i][0]),
                       std::min(_bounds[2], _cells[i][1]), std::max(_bounds[3], _cells[i][1])};
            _widest = std::max(_widest, _bodies[i].radius);
            ++_starts[BucketOf(_cells[i][0], _cells[i][1]) + 1];
        }
        for (std::size_t i = 1; i < _starts.size(); ++i)
        {
            _starts[i] += _starts[i - 1];
        }
        _inCells.resize(_starts.back());
        std::vector<std::uint32_t> next(_starts.begin(), _starts.end() - 1);
        for (std::size_t i = 0; i < _bodies.size(); ++i)
        {
            if (!isLarge(_bodies[i]))
            {
                _inCells[next[BucketOf(_cells[i][0], _cells[i][1])]++] = static_cast<std::uint32_t>(i);
            }
        }
    }

    std::size_t SteerField::Nearest(const SteerPoint &point, const float reach, const std::span<std::uint32_t, kMost> found,
                                    const Entity but) const
    {
        if (_bodies.empty() || !IsFinite(point) || !(reach >= 0.0f))
        {
            return 0;
        }
        std::array<float, kMost> distances{};
        std::size_t count = 0;
        const Flat at = InPlane(point, _plane);
        const auto look = [&](const std::uint32_t index)
        {
            const SteerNeighbour &body = _bodies[index];
            if (but && body.entity == but)
            {
                return;
            }
            const float distance = (_plane == SteerPlane::Space ? Length(Minus(body.position, point))
                                                                : Length(InPlane(body.position, _plane) - at)) -
                                   body.radius;
            if (!(distance <= reach) || (count == kMost && !(distance < distances[count - 1])))
            {
                return;
            }
            // Behind those that are as near: the first added stays first
            std::size_t place = count < kMost ? count++ : count - 1;
            for (; place > 0 && distances[place - 1] > distance; --place)
            {
                distances[place] = distances[place - 1];
                found[place] = found[place - 1];
            }
            distances[place] = distance;
            found[place] = index;
        };
        for (const std::uint32_t index : _large)
        {
            look(index);
        }
        if (_inCells.empty())
        {
            return count;
        }

        const std::int32_t column = CellOf(at.x);
        const std::int32_t row = CellOf(at.y);
        const auto cell = [&](const std::int32_t c, const std::int32_t r)
        {
            const std::size_t bucket = BucketOf(c, r);
            for (std::uint32_t i = _starts[bucket]; i < _starts[bucket + 1]; ++i)
            {
                if (_cells[_inCells[i]][0] == c && _cells[_inCells[i]][1] == r)
                {
                    look(_inCells[i]);
                }
            }
        };
        // Ring by ring. Whoever is in ring n is at least n - 1 cells away.
        const float rings = std::min((reach + _widest) / _cell + 1.0f, 1.0e6f);
        for (std::int32_t ring = 0; static_cast<float>(ring) <= rings; ++ring)
        {
            const float least = static_cast<float>(ring - 1) * _cell - _widest;
            if (count == kMost && least > distances[count - 1])
            {
                break;
            }
            // Outside of what is in use there is nothing to find
            const std::int32_t left = std::max(column - ring, _bounds[0]);
            const std::int32_t right = std::min(column + ring, _bounds[1]);
            const std::int32_t low = std::max(row - ring, _bounds[2]);
            const std::int32_t high = std::min(row + ring, _bounds[3]);
            for (std::int32_t r = low; r <= high; ++r)
            {
                if (r == row - ring || r == row + ring)
                {
                    for (std::int32_t c = left; c <= right; ++c)
                    {
                        cell(c, r);
                    }
                    continue;
                }
                if (left == column - ring && left <= right)
                {
                    cell(left, r);
                }
                if (right == column + ring && left <= right)
                {
                    cell(right, r);
                }
            }
            if (column - ring <= _bounds[0] && column + ring >= _bounds[1] && row - ring <= _bounds[2] && row + ring >= _bounds[3])
            {
                break; // that was all of it
            }
        }
        return count;
    }

    SteerPoint SteerField::Steer(const SteerWish &wish, const float dt) const
    {
        const float speed = Positive(wish.speed);
        const float radius = Positive(wish.radius);
        const float spacing = Positive(wish.spacing);
        const bool isSpace = wish.plane == SteerPlane::Space;
        const float lookAhead = isSpace ? 0.0f : Positive(wish.lookAhead);
        SteerPoint wanted = Along(wish.wanted, wish.plane);
        if (!(spacing > 0.0f || lookAhead > 0.0f) || !IsFinite(wish.position) || !IsFinite(wish.velocity) || !IsFinite(wanted))
        {
            return wanted;
        }
        std::array<std::uint32_t, kMost> near;
        const std::size_t count = Nearest(wish.position, radius + std::max(spacing, speed * lookAhead), near, wish.entity);

        // Away from those that are too near, the more the nearer they are. It is a wish too: going round comes after it.
        SteerPoint away;
        for (std::size_t i = 0; i < count && spacing > 0.0f; ++i)
        {
            const SteerNeighbour &other = _bodies[near[i]];
            const SteerPoint apart = Along(Minus(wish.position, other.position), wish.plane);
            const float distance = Length(apart);
            const float gap = distance - radius - other.radius;
            if (gap >= spacing || !(distance > 1.0e-6f) ||
                (!isSpace && std::fabs(Across(wish.position, wish.plane) - Across(other.position, wish.plane)) > radius + other.radius + spacing))
            {
                continue;
            }
            const float push = speed * std::min(1.0f - gap / spacing, 1.0f) / distance;
            away = {away.x + apart.x * push, away.y + apart.y * push, away.z + apart.z * push};
        }
        wanted = {wanted.x + away.x, wanted.y + away.y, wanted.z + away.z};
        if (const float length = Length(wanted); length > speed)
        {
            const float part = speed / length;
            wanted = {wanted.x * part, wanted.y * part, wanted.z * part};
        }
        if (!(lookAhead > 0.0f) || count == 0)
        {
            return wanted;
        }

        const Flat at = InPlane(wish.position, wish.plane);
        const Flat velocity = InPlane(wish.velocity, wish.plane);
        Flat asked = InPlane(wanted, wish.plane);
        bool isMet = false;
        std::array<Border, kMost> borders;
        std::size_t used = 0;
        for (std::size_t i = 0; i < count; ++i)
        {
            const SteerNeighbour &other = _bodies[near[i]];
            const float both = radius + other.radius;
            if (!(both > 0.0f) || std::fabs(Across(wish.position, wish.plane) - Across(other.position, wish.plane)) > both)
            {
                continue; // it is above or below
            }
            const Flat apart = InPlane(other.position, wish.plane) - at;
            // Less far ahead the nearer it is: a ring of them that all want through the middle would stand for ever
            const float seconds = std::min(lookAhead, std::max(0.25f, 0.5f * (Length(apart) - both) / speed));
            borders[used++] = BorderOf(apart, velocity, InPlane(other.velocity, wish.plane), both, seconds, std::max(dt, 0.1f),
                                       other.yields ? 0.5f : 1.0f, wish.entity < other.entity);
            // Not behind, and they come together
            isMet = isMet || (Dot(asked, apart) > 0.0f && Dot(asked - InPlane(other.velocity, wish.plane), apart) >
                                                              0.02f * speed * Length(apart));
        }
        const std::span<const Border> lines(borders.data(), used);
        if (isMet)
        {
            // Rather past them on one side, the same for all: two that meet head on do not both wait for the other, and many
            // that want through one point go round it. Once they stand there it is too late: nobody can move first.
            const Flat alone = InPlane(Along(wish.wanted, wish.plane), wish.plane);
            asked = {asked.x + kAside * alone.y, asked.y - kAside * alone.x};
        }
        Flat best;
        if (const std::size_t kept = WithinBorders(lines, speed, asked, false, best); kept < used)
        {
            LeastBad(lines, kept, speed, best);
        }
        return wish.plane == SteerPlane::Picture ? SteerPoint{best.x, best.y, 0.0f} : SteerPoint{best.x, 0.0f, best.y};
    }

    SteerPoint TowardsVelocity(const SteerPoint &now, const SteerPoint &wanted, const float most)
    {
        const SteerPoint change = Minus(wanted, now);
        const float length = Length(change);
        if (!(length > most))
        {
            return wanted;
        }
        const float part = most / length;
        return {now.x + change.x * part, now.y + change.y * part, now.z + change.z * part};
    }

    void AddBodies(const Entities &entities, const SteerPlane plane, SteerField &field)
    {
        const std::array bodies{IdOf<Position>(), IdOf<Body>()};
        const std::array more{IdOf<Velocity>(), IdOf<Steering>(), IdOf<Parent>()};
        for (const ChunkView &chunk : entities.Chunks(bodies, more))
        {
            const auto positions = chunk.Read<Position>();
            const auto sizes = chunk.Read<Body>();
            const auto velocities = chunk.TryRead<Velocity>();
            const auto steering = chunk.TryRead<Steering>();
            const bool isAttached = !chunk.TryRead<Parent>().empty(); // its velocity is not one in the world
            for (std::size_t i = 0; i < chunk.Count(); ++i)
            {
                field.Add({.position = PointOf(positions[i]),
                           .velocity = velocities.empty() || isAttached ? SteerPoint{} : PointOf(velocities[i]),
                           .radius = sizes[i].radius,
                           .yields = !steering.empty() && !isAttached && PlaneOf(steering[i].plane) == plane &&
                                     plane != SteerPlane::Space && steering[i].lookAhead > 0.0f,
                           .entity = chunk.Handles()[i]});
            }
        }
    }

    // ===== SteerSystem =====

    namespace
    {
        /// The other entity's place, or where it was last
        void Follow(const Entities &entities, const Entity entity, SteerPoint &point)
        {
            if (const Position *const position = entity ? entities.Get<Position>(entity) : nullptr)
            {
                point = PointOf(*position);
            }
        }

        SteerPoint WantedOf(const SteerPoint &at, const Steering &steering, const Seek *const seek, const Flee *const flee, const float dt)
        {
            const SteerPlane plane = PlaneOf(steering.plane);
            const float speed = Positive(steering.speed);
            SteerPoint wanted;
            if (seek != nullptr)
            {
                const SteerPoint way = Along(Minus(seek->target, at), plane);
                const float distance = Length(way);
                if (distance > std::max(Positive(seek->stoppingDistance), 1.0e-5f) && std::isfinite(distance))
                {
                    const float slowing = Positive(seek->slowingDistance);
                    // Never past it in one tick
                    const float pace = std::min(distance < slowing ? speed * distance / slowing : speed, distance / dt) / distance;
                    wanted = {way.x * pace, way.y * pace, way.z * pace};
                }
            }
            if (flee != nullptr)
            {
                const SteerPoint way = Along(Minus(at, flee->from), plane);
                const float distance = Length(way);
                const float reach = Positive(flee->distance);
                if (distance < reach)
                {
                    // At full speed when it is near, and that counts for more than what it seeks
                    const float part = std::min(2.0f * (1.0f - distance / reach), 1.0f) * 2.0f * speed;
                    if (distance > 1.0e-5f)
                    {
                        wanted = {wanted.x + way.x * part / distance, wanted.y + way.y * part / distance,
                                  wanted.z + way.z * part / distance};
                    }
                    else
                    {
                        wanted.x += part;
                    }
                }
            }
            const float length = Length(wanted);
            const float part = length > speed ? speed / length : 1.0f;
            return {wanted.x * part, wanted.y * part, wanted.z * part};
        }

        /// `from` turned towards a direction in the plane by at most so many radians: about y with +z in front on the ground,
        /// about z with +x in front in a picture
        Rotation Turned(const Rotation &from, const Flat &way, const SteerPlane plane, const float most)
        {
            constexpr double kPi = 3.14159265358979323846;
            const double x = from.x, y = from.y, z = from.z, w = from.w;
            const bool isPicture = plane == SteerPlane::Picture;
            const double now = isPicture ? Math::Atan2(2.0 * (x * y + w * z), 1.0 - 2.0 * (y * y + z * z))
                                         : Math::Atan2(2.0 * (x * z + w * y), 1.0 - 2.0 * (x * x + y * y));
            double turn = (isPicture ? Math::Atan2(way.y, way.x) : Math::Atan2(way.x, way.y)) - now;
            turn = turn > kPi ? turn - 2 * kPi : (turn < -kPi ? turn + 2 * kPi : turn);
            const double half = (now + std::clamp(turn, -static_cast<double>(most), static_cast<double>(most))) / 2;
            const auto sin = static_cast<float>(Math::Sin(half));
            const auto cos = static_cast<float>(Math::Cos(half));
            return isPicture ? Rotation{0.0f, 0.0f, sin, cos} : Rotation{0.0f, sin, 0.0f, cos};
        }

        /// The bodies of one tick, for each plane that somebody steers in
        struct SteerScratch
        {
            std::array<std::optional<SteerField>, 3> fields;

            void Begin(const Entities &entities, const std::vector<SteerNeighbour> *const guests)
            {
                std::array<float, 3> reach{-1.0f, -1.0f, -1.0f};
                const std::array steers{IdOf<Position>(), IdOf<Steering>()};
                for (const ChunkView &chunk : entities.Chunks(steers))
                {
                    for (const Steering &steering : chunk.Read<Steering>())
                    {
                        const SteerPlane plane = PlaneOf(steering.plane);
                        const float ahead = plane == SteerPlane::Space ? 0.0f : Positive(steering.speed) * Positive(steering.lookAhead);
                        float &most = reach[static_cast<std::size_t>(plane)];
                        most = std::max({most, Positive(steering.spacing), ahead});
                    }
                }
                for (std::size_t i = 0; i < fields.size(); ++i)
                {
                    if (reach[i] <= 0.0f)
                    {
                        fields[i].reset(); // nobody there minds the others
                        continue;
                    }
                    SteerField &field = fields[i] ? *fields[i] : fields[i].emplace();
                    field.Clear();
                    const auto plane = static_cast<SteerPlane>(i);
                    AddBodies(entities, plane, field);
                    if (guests != nullptr)
                    {
                        for (const SteerNeighbour &guest : *guests)
                        {
                            field.Add(guest);
                        }
                    }
                    field.Sort(plane, reach[i]);
                }
            }
        };

        /// It reads the Position of any entity, which nothing writes now, and the others' velocities as they were before
        void SteerChunk(const Entities &entities, const SteerScratch &scratch, const ChunkView &chunk)
        {
            const float dt = chunk.DeltaTime();
            if (!(dt > 0.0f))
            {
                return;
            }
            const auto positions = chunk.Read<Position>();
            const auto steering = chunk.Read<Steering>();
            const auto velocities = chunk.TryWrite<Velocity>();
            const auto rotations = chunk.TryWrite<Rotation>();
            const auto bodies = chunk.TryWrite<Body>();
            const auto seeks = chunk.TryWrite<Seek>();
            const auto flees = chunk.TryWrite<Flee>();
            for (std::size_t i = 0; i < chunk.Count(); ++i)
            {
                const Entity self = chunk.Handles()[i];
                if (velocities.empty())
                {
                    chunk.Commands().Set(self, Velocity{}); // it begins in the next tick
                    continue;
                }
                if (!seeks.empty())
                {
                    Follow(entities, seeks[i].entity, seeks[i].target);
                }
                if (!flees.empty())
                {
                    Follow(entities, flees[i].entity, flees[i].from);
                }
                const SteerPlane plane = PlaneOf(steering[i].plane);
                const SteerPoint at = PointOf(positions[i]);
                const SteerPoint now = PointOf(velocities[i]);
                const SteerPoint flat = Along(now, plane);
                SteerPoint wanted = WantedOf(at, steering[i], seeks.empty() ? nullptr : &seeks[i], flees.empty() ? nullptr : &flees[i], dt);
                if (const auto &field = scratch.fields[static_cast<std::size_t>(plane)])
                {
                    wanted = field->Steer({.position = at,
                                           .velocity = flat,
                                           .wanted = wanted,
                                           .speed = steering[i].speed,
                                           .radius = bodies.empty() ? 0.0f : bodies[i].radius,
                                           .spacing = steering[i].spacing,
                                           .lookAhead = steering[i].lookAhead,
                                           .plane = plane,
                                           .entity = self},
                                          dt);
                }
                const float acceleration = Positive(steering[i].acceleration);
                const SteerPoint next = acceleration > 0.0f ? TowardsVelocity(flat, wanted, acceleration * dt) : wanted;
                velocities[i] = {next.x, plane == SteerPlane::Ground ? now.y : next.y, plane == SteerPlane::Picture ? now.z : next.z};

                const Flat way = InPlane(next, plane);
                if (steering[i].turnSpeed > 0.0f && plane != SteerPlane::Space && Dot(way, way) > 1.0e-4f)
                {
                    const Rotation turned = Turned(rotations.empty() ? Rotation{} : rotations[i], way, plane,
                                                   Positive(steering[i].turnSpeed) * 0.017453292f * dt);
                    if (rotations.empty())
                    {
                        chunk.Commands().Set(self, turned);
                    }
                    else
                    {
                        rotations[i] = turned;
                    }
                }
            }
        }
    }

    void AddSteerSystem(Entities &entities, SteerGuests guests)
    {
        const auto scratch = std::make_shared<SteerScratch>();
        entities.AddSystem({
            .name = "SteerSystem",
            .order = EntitySystem::kEngineOrder,
            .reads = {IdOf<Position>(), IdOf<Steering>()},
            .without = {IdOf<Parent>()},
            .optional = {IdOf<Velocity>(), IdOf<Rotation>(), IdOf<Body>(), IdOf<Seek>(), IdOf<Flee>()},
            .update = [&entities, scratch](const ChunkView &chunk) { SteerChunk(entities, *scratch, chunk); },
            .begin = [&entities, scratch, guests = std::move(guests)](unsigned) { scratch->Begin(entities, guests.get()); },
        });
    }
}
