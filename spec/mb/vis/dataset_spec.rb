# frozen_string_literal: true

DATASET_SETTINGS = {
  visible: 0.5,
  position: [1.0, 2.0, 3.0],
  scale: [0.5, 2.0, 4.0],
  rotation: [10.0, 20.0, 30.0],
  pre_rotation: [-10.0, 0.0, 45.0],
  draw: :triangle_fan,
  thickness: 7.0,
  stipple: true,
  color: :hue_fade,
  depth: :less,
  clear_depth: true,
  idle_speed: 0.25,
  subset: [-3, 20],
  offset: { interval: 10, distance: [0.5, 0.0, 1.5] },
  vectors: { axis: :z, offset: 2, interval: 3, thickness: 4.0 },
  clip: { x: [-1.0, nil], y: [nil, 0.5], z: [0.25, 2.0], labels: true }
}.freeze

RSpec::Matchers.define_negated_matcher(:not_change, :change)

RSpec.describe(MB::Vis::Dataset, skip: ENV['DISPLAY'].to_s.empty? && 'DISPLAY is not set') do
  let(:dataset) { MB::Vis.dataset(1) }

  around do |example|
    MB::Vis::GL.start('dataset spec', width: 100, height: 100)
    example.run
  ensure
    MB::Vis::GL.stop
  end

  # Returns points with the given X coordinates
  def points(*coords)
    Numo::SFloat.cast(coords.map { |x| [x, 0.5, 0.25, 1, 0.5, 0, 1, 0] })
  end

  def no_points
    Numo::SFloat.zeros(0, 8)
  end

  # Returns the X coordinates of a dataset's points
  def shown(id = 1)
    MB::Vis.dataset(id).state[:points].to_a.filter_map(&:first) # NArrays without any rows return [[]]
  end

  # Returns a dataset's state without what changes over time
  def settings(id = 1)
    MB::Vis.dataset(id).state&.except(:shown, :points)
  end

  describe '#update' do
    DATASET_SETTINGS.each do |name, value|
      it "changes only #{name}" do
        dataset.clear
        before = settings
        dataset.update(name => value)
        expect(settings).to eq(before.merge(name => value))
      end
    end

    it 'accepts everything that state returns' do
      dataset.update(**DATASET_SETTINGS)
      MB::Vis.dataset(2).update(**settings.slice(:parent, *DATASET_SETTINGS.keys))
      expect(settings(2)).to eq(settings)
    end

    it 'removes settings with nil' do
      removed = { subset: nil, offset: nil, vectors: nil, clip: nil }
      dataset.update(**DATASET_SETTINGS.slice(*removed.keys))
      dataset.update(**removed)
      expect(settings).to include(removed)
    end

    it 'uses defaults for optional parts of vectors' do
      dataset.update(vectors: { axis: :y })
      expect(settings[:vectors]).to eq({ axis: :y, offset: 0, interval: 1, thickness: nil })
    end

    it 'uses defaults for optional parts of other settings' do
      dataset.update(offset: { distance: [1, 0, 0] }, clip: { y: [0, 1] }, subset: [5, nil])
      expect(settings).to include(
        offset: { interval: 1, distance: [1, 0, 0] }, subset: [5, -1],
        clip: { x: [nil, nil], y: [0, 1], z: [nil, nil], labels: false }
      )
    end

    it 'makes changes in order' do
      dataset.update(position: [1, 1, 1], move: [1, 2, 3], resize: [2, 2, 2], scale: [3, 3, 3], turn: [0, 0, 5])
      expect(settings).to include(position: [2, 3, 4], scale: [3, 3, 3], rotation: [0, 0, 5])
    end

    it 'can set the parent' do
      dataset.update(parent: MB::Vis.dataset(3))
      expect(settings[:parent]).to eq(3)
    end

    it 'can remove the parent' do
      dataset.update(parent: 3)
      dataset.update(parent: nil)
      expect(settings[:parent]).to be_nil
    end

    it 'ignores a parent that already belongs to the dataset' do
      dataset.update(parent: 3)
      MB::Vis.dataset(3).update(parent: 1)
      expect(settings(3)[:parent]).to be_nil
    end

    it 'accepts no parent for datasets that cannot have one' do
      expect(MB::Vis.dataset(0).update(parent: nil)).to be(true)
    end

    it 'recovers from a scale that became infinite' do
      dataset.update(scale: [1e30, 1, 1], resize: [1e30, 1, 1], jump: true)
      dataset.state
      dataset.update(scale: [1, 1, 1])
      sleep 0.3
      expect(dataset.state[:shown][:scale]).to eq([1, 1, 1])
    end

    it 'can skip the animation for some changes' do
      dataset.update(position: [5, 0, 0], rotation: [0, 90, 0], jump: :rotation)
      expect(dataset.state[:shown]).to include(rotation: [0, 90, 0], position: [be < 5, 0, 0])
    end

    it 'can skip the animation for all changes' do
      dataset.update(position: [5, 0, 0], rotation: [0, 90, 0], jump: true)
      expect(dataset.state[:shown]).to include(rotation: [0, 90, 0], position: [5, 0, 0])
    end

    it 'can go back to the original transform' do
      dataset.clear
      before = settings.slice(:position, :scale, :rotation, :pre_rotation)
      dataset.update(**DATASET_SETTINGS, home: true)
      expect(settings).to include(before)
    end

    it 'does the same as commands for transforms' do
      dataset.update(position: [1, 2, 3], move: [0, 0, 1], turn: [0, 400, 0], resize: [1, 2, 3], clear: true)
      commands = ['POS 1 2 3', 'MOVE 0 0 1', 'TURN 0 400 0', 'SCALE 1 2 3', 'CLEAR']
      MB::Vis::FastGL.push(*commands.map { "DATASET 2 #{it}" })
      expect(settings).to eq(settings(2))
    end

    it 'does the same as commands for drawing' do
      dataset.update(clear: true, offset: { distance: [0, 0, 1] }, vectors: { axis: :x, interval: 2 }, draw: :lines)
      MB::Vis::FastGL.push("DATASET 2 CLEAR\nDATASET 2 OFFSET 1 0 0 1\nDATASET 2 VECTORS X 0 2\nDATASET 2 DRAW LINES")
      expect(settings).to eq(settings(2))
    end

    {
      'an unknown change' => { colour: :hue },
      'an unknown drawing mode' => { draw: :line },
      'a string instead of a symbol' => { draw: 'lines' },
      'an unknown color mode' => { color: 8 },
      'too few coordinates' => { position: [1, 2] },
      'NaN' => { scale: [1, 1, Float::NAN] },
      'a number that is too big' => { position: [1e39, 0, 0] },
      'a negative subset length' => { subset: [0, -7] },
      'false for an action' => { clear: false },
      'a negative count' => { remove_first: -1 },
      'points with the wrong shape' => { points: [[1, 2, 3]] },
      'an unknown clip axis' => { clip: { w: [0, 1] } },
      'vectors without an axis' => { vectors: { interval: 1 } },
      'an offset interval of 0' => { offset: { distance: [0, 0, 0], interval: 0 } },
      'itself as a parent' => { parent: 1 },
      'an overlay as a parent' => { parent: -5 }
    }.each do |name, change|
      it "raises an error for #{name}" do
        expect { dataset.update(**change) }.to raise_error(ArgumentError)
      end
    end

    it "doesn't change anything if there's an error" do
      dataset.clear
      expect { dataset.update(thickness: 9, draw: :line) }.to raise_error(ArgumentError)
        .and(not_change { settings })
    end

    it 'raises an error for the wrong type of number' do
      expect { dataset.update(thickness: '3') }.to raise_error(TypeError)
    end

    it "doesn't allow destroying the default dataset" do
      expect { MB::Vis.dataset(0).destroy }.to raise_error(ArgumentError, /destroyed/)
    end

    it "doesn't allow using the scratch dataset" do
      expect { MB::Vis.dataset(-1).clear }.to raise_error(ArgumentError, /reserved/)
    end
  end

  describe 'changing points' do
    it 'keeps labels and settings when replacing points' do
      MB::Vis::FastGL.push('CLEAR', points(9), 'LABEL 0 0 0 1 1 1 1 5 hello', 'DATASET 1 PUSH', 'DATASET 1 SUBSET 1 2')
      before = settings
      dataset.points = points(1, 2, 3)
      expect(dataset.state).to include(before)
    end

    it "doesn't use the scratch dataset" do
      MB::Vis::FastGL.push('CLEAR', points(7, 8))
      dataset.points = points(1)
      expect(MB::Vis::FastGL.state[:scratch][:points]).to eq(points(7, 8))
    end

    it 'keeps every column of the points' do
      array = Numo::SFloat[[1, 2, 3, 0.1, 0.2, 0.3, 0.4, 1], [4, 5, 6, 0.5, 0.6, 0.7, 0.8, 0]]
      dataset.points = array
      expect(dataset.state[:points]).to eq(array)
    end

    it 'can add points to either end' do
      dataset.points = points(3, 4)
      dataset.append(points(5, 6))
      dataset.prepend(points(1, 2))
      expect(shown).to eq([1, 2, 3, 4, 5, 6])
    end

    it 'can scroll forward' do
      dataset.points = points(1, 2, 3)
      dataset.append(points(4, 5), shift: true)
      expect(shown).to eq([3, 4, 5])
    end

    it 'can scroll backward' do
      dataset.points = points(3, 4, 5)
      dataset.prepend(points(1, 2), shift: true)
      expect(shown).to eq([1, 2, 3])
    end

    it 'can remove points from either end' do
      dataset.update(points: points(1, 2, 3, 4), remove_first: 1, remove_last: 2)
      expect(shown).to eq([2])
    end

    it 'can remove more points than there are' do
      dataset.update(points: points(1, 2), remove_first: 10)
      expect(shown).to eq([])
    end

    it 'can add points to a new dataset' do
      dataset.append(points(1))
      expect(shown).to eq([1])
    end

    it 'can replace points with none' do
      dataset.update(points: points(1))
      dataset.points = no_points
      expect(shown).to eq([])
    end

    it 'grows for large arrays' do
      dataset.points = points(1)
      dataset.prepend(Numo::SFloat.ones(100_000, 8))
      expect(dataset.state[:points][100_000, true]).to eq(points(1)[0, true])
    end

    it "doesn't use more memory each time it is reset" do
      300.times { dataset.update(reset: true, points: points(1)) }
      expect(shown).to eq([1])
    end

    it 'can push different numbers of points from the scratch dataset' do
      [2000, 1, 600, 0, 3000].each do |count|
        MB::Vis::FastGL.push('CLEAR', Numo::SFloat.ones(count, 8), 'DATASET 1 PUSH')
        expect(dataset.state[:points].shape).to eq([count, 8])
      end
    end

    it 'can use the scratch dataset after pushing it to a new dataset' do
      MB::Vis::FastGL.push(
        points(1), 'DATASET 1 PUSH', 'DATASET 2 PUSH', 'DATASET 3 APPEND', 'DATASET 4 PREPEND',
        points(2), 'DATASET 5 PUSH', 'DATA 3 0 0 1 1 1 1 0', 'DATASET 6 PUSH'
      )
      expect((1..6).map { |id| shown(id) }).to eq([[1], [], [], [], [2], [3]])
    end

    it 'accepts views of other arrays' do
      dataset.points = points(1, 2, 3, 4)[(0..).step(2), true]
      expect(shown).to eq([1, 3])
    end
  end

  describe 'MB::Vis.update' do
    # Returns the X coordinates of each dataset's position
    def positions(*ids)
      ids.map { |id| settings(id)[:position][0] }
    end

    it 'changes several datasets, using datasets or IDs', :aggregate_failures do
      expect(MB::Vis.update(dataset => { position: [1, 0, 0], thickness: 9 }, 2 => { position: [2, 0, 0] })).to be(true)
      expect(positions(1, 2)).to eq([1, 2])
      expect(settings[:thickness]).to eq(9)
    end

    it 'can mix points of different sizes with other changes' do
      changes = (1..50).to_h { |i| [i, { position: [i, 0, 0], points: points(*1..i), turn: [0, i, 0] }] }
      MB::Vis.update(**changes)

      (1..50).each do |i|
        expect(MB::Vis.dataset(i).state).to include(position: [i, 0, 0], points: points(*1..i), rotation: [0, i, 0])
      end
    end

    it 'can use a dataset again after destroying it', :aggregate_failures do
      dataset.update(thickness: 9)
      MB::Vis.update(1 => { destroy: true, position: [4, 0, 0] }, 2 => { parent: dataset })
      expect(settings).to include(position: [4, 0, 0], thickness: 3)
      expect(settings(2)[:parent]).to eq(1)
    end

    it "doesn't change any dataset if there's an error" do
      MB::Vis.update(1 => { clear: true }, 2 => { clear: true })
      expect { MB::Vis.update(1 => { position: [1, 1, 1] }, 2 => { draw: :line }) }.to raise_error(ArgumentError)
        .and(not_change { [settings, settings(2)] })
    end

    it 'does nothing without any changes', :aggregate_failures do
      expect(MB::Vis.update).to be(true)
      expect(MB::Vis.update(7 => {})).to be(true)
      expect(settings(7)).to be_nil
    end

    it 'does nothing without any changes after the window closes', :aggregate_failures do
      MB::Vis::GL.stop
      expect(MB::Vis.update(7 => {})).to be(true)
      expect { MB::Vis.update(7 => { clear: true }) }.to raise_error(RuntimeError)
    end

    it 'raises an error for the wrong types', :aggregate_failures do
      expect { MB::Vis.update(1 => [1, 2]) }.to raise_error(TypeError)
      expect { MB::Vis.update('1' => { clear: true }) }.to raise_error(TypeError)
      expect { MB::Vis.update(-1 => { clear: true }) }.to raise_error(ArgumentError, /reserved/)
    end
  end

  it 'can be hidden' do
    dataset.hide
    expect(settings[:visible]).to eq(0)
  end

  it 'can be shown again' do
    dataset.hide
    dataset.show
    expect(settings[:visible]).to eq(1)
  end

  it 'moves, turns, and resizes only the given directions' do
    dataset.move(z: 2)
    2.times { dataset.turn(y: 15) }
    dataset.resize(x: 3)
    expect(settings).to include(position: [0, 0, 2], rotation: [0, 30, 0], scale: [3, 1, 1])
  end

  it 'has no state after being destroyed' do
    dataset.clear
    dataset.destroy
    expect(dataset.state).to be_nil
  end
end
