# frozen_string_literal: true

RSpec.describe(MB::Vis::GL) do
  describe '.close' do
    it 'raises an error if the window does not yet exist' do
      expect { described_class.close }.to raise_error(/not yet/)
    end
  end

  describe '.swap' do
    it 'raises an error if the window does not yet exist' do
      expect { described_class.swap }.to raise_error(/not initialized/)
    end
  end
end
