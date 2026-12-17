// Loaded on demand (its own chunk): the Lucide icon set, ISC licence (public/licenses/Lucide-LICENSE.txt).
import nodes from "lucide-static/icon-nodes.json";
import tags from "lucide-static/tags.json";

export type IconNode = Array<[string, Record<string, string>]>;
export const ICON_NODES = nodes as unknown as Record<string, IconNode>;
export const ICON_TAGS = tags as unknown as Record<string, string[]>;
