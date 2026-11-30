// The orientations a mobile build allows: build.targets.<target>.orientations, or the coarser build.targets.<target>
// .orientation (docs/build-targets.html#settings). A direction says where the top of the device points, as seen by a
// player facing the screen: landscape-left has it on the left.
import { BuildError } from './report.mjs';

/** Every direction, in the order lists are written in: a quarter turn anticlockwise from one to the next */
export const DIRECTIONS = ['portrait', 'landscape-left', 'portrait-upside-down', 'landscape-right'];

const COARSE = {
  any: DIRECTIONS,
  landscape: ['landscape-left', 'landscape-right'],
  portrait: ['portrait', 'portrait-upside-down'],
};

/**
 * The directions a target's settings allow, in DIRECTIONS' order: all four when they say nothing. Throws a BuildError
 * naming the key at fault. where is the settings' place in the project file (build.targets.android).
 */
export function allowedDirections(settings, where) {
  const { orientation, orientations } = settings ?? {};
  if (orientations !== undefined) {
    if (orientation !== undefined) throw new BuildError(`${where}: set orientation or orientations, not both`);
    if (!Array.isArray(orientations) || orientations.length === 0 || orientations.some((d) => !DIRECTIONS.includes(d))
      || new Set(orientations).size !== orientations.length) {
      throw new BuildError(`${where}.orientations must list one or more of ${DIRECTIONS.join(', ')}, each once`);
    }
    return DIRECTIONS.filter((d) => orientations.includes(d));
  }
  if (!Object.hasOwn(COARSE, orientation ?? 'any')) throw new BuildError(`${where}.orientation must be "any", "landscape" or "portrait"`);
  return [...COARSE[orientation ?? 'any']];
}
